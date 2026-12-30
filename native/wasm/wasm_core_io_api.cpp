#include "frame_wasm_abi.hpp"

#include "editor/ungroup.hpp"
#include "scene/scene_store.hpp"
#include "editor/selection.hpp"
#include "editor/parent_edit.hpp"
#include "editor/property_edit.hpp"
#include "editor/transform_edit.hpp"
#include "editor/solo_edit.hpp"
#include "editor/delete_edit.hpp"
#include "editor/creation_edit.hpp"
#include "editor/copy_edit.hpp"
#include "editor/convert_edit.hpp"
#include "editor/component_selection.hpp"
#include "editor/material_edit.hpp"
#include "editor/uv_edit.hpp"
#include "editor/replica_graph.hpp"
#include "editor/spline_ops_edit.hpp"
#include "editor/mesh_ops_edit.hpp"
#include "editor/inspection.hpp"
#include "geometry/normal_map_kernel.hpp"
#include <cstddef>
#include "editor/position.hpp"
#include "editor/pixel_plan.hpp"
#include "scene/lighting.hpp"
#include "scene/viewport_camera.hpp"
#include "editor/rescale.hpp"
#include "editor/numeric_scrub.hpp"
#include "editor/fields_contract.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_service.hpp"
#include "editor/command_validation.hpp"
#include "editor/history_edit.hpp"
#include "geometry/clearance_kernel.hpp"
#include "geometry/mesh_incidence.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::wasm_abi {

namespace {

bool validInputBytes(const void* p, size_t size) {
    if (!p) return size == 0;
#ifdef __EMSCRIPTEN__
    const uintptr_t start = reinterpret_cast<uintptr_t>(p);
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && size <= heapSize - start;
#else
    return size <= UINTPTR_MAX - reinterpret_cast<uintptr_t>(p);
#endif
}

} // namespace

} // namespace frame::wasm_abi

using namespace frame;
using namespace frame::wasm_abi;

namespace {
// Each observation starts with its word span, kind and UTF-16 length or
// element count. Children are preceded by a UTF-8 key or an array ordinal.
// Numeric vectors and owner lists supply extrema and type witnesses only.
// No file, document text, mesh or arbitrary plugin payload is deserialized.
struct ArgumentView {
    using Kind = editor::argument::Kind;
    std::span<const u32> words;
    bool deferred;
    Kind kind() const { return static_cast<Kind>(words[1]); }
    size_t count() const { return words[2]; }
    bool placeholder() const { return deferred && words[1] == 7; }
    double number() const {
        double value;
        std::memcpy(&value, words.data() + 3, sizeof(value));
        return value;
    }
    std::string_view text() const {
        if (kind() != Kind::String || count() > words.size_bytes() - 12) return {};
        return {reinterpret_cast<const char*>(words.data() + 3), count()};
    }
    bool atMost(size_t n) const { return count() <= n; }
    static bool valid(std::span<const u32> input) {
        return input.size() >= 3 && input[0] == input.size() && input[1] <= 7 &&
               (input[1] != static_cast<u32>(Kind::Number) || input.size() == 5);
    }
    template<bool object, class F> bool each(F f) const {
        auto tail = words.subspan(3);
        size_t visited = 0;
        while (!tail.empty()) {
            const auto key = tail.front();
            tail = tail.subspan(1);
            std::string_view name;
            if constexpr (object) {
                if (key > tail.size_bytes()) return false;
                name = {reinterpret_cast<const char*>(tail.data()), key};
                tail = tail.subspan((size_t{key} + 3) / 4);
            } else if (key >= count()) return false;
            if (tail.empty() || tail.front() > tail.size()) return false;
            const ArgumentView child{tail.first(tail.front()), deferred};
            if (!valid(child.words)) return false;
            if constexpr (object) {
                if (!f(name, child)) return false;
            } else if (!f(key, child)) return false;
            tail = tail.subspan(child.words.size());
            ++visited;
        }
        return object ? visited == count() : visited || !count();
    }
    template<class F> bool members(F f) const { return each<true>(f); }
    template<class F> bool items(F f) const { return each<false>(f); }
    bool has(std::string_view field) const {
        bool found = false;
        members([&](std::string_view name, ArgumentView) { return !(found = name == field); });
        return found;
    }
    ArgumentView get(std::string_view field) const {
        ArgumentView result{{}, false};
        if (!words.empty() && kind() == Kind::Object) members([&](std::string_view name, ArgumentView value) {
            if (name != field) return true;
            result = value;
            return false;
        });
        return result;
    }
    std::string_view stringField(std::string_view name) const {
        const auto field = get(name);
        return field.words.empty() ? std::string_view{} : field.text();
    }
};
} // namespace

// A successful call returns the host fences. Failures borrow an error until
// the next validation. An invalid ABI span is never written through.
FRAME_WASM_EXPORT u32 frame_wasm_command_validate_v1(u32 op, u32* data, u32 count, u32 deferred) {
    if (!data || count < 3 || count > UINT32_MAX / sizeof(u32) ||
        reinterpret_cast<uintptr_t>(data) % alignof(u32) || !validInputBytes(data, count * sizeof(u32))) return 0;
    const ArgumentView root{{data, count}, deferred != 0};
    const auto* spec = editor::publicCommand(static_cast<editor::Operation>(op));
    static std::string error;
    error.clear();
    if (!spec || deferred > 1 || !ArgumentView::valid(root.words) || root.placeholder() ||
        !editor::argument::validate(*spec->input, root, error)) {
        data[0] = static_cast<u32>(reinterpret_cast<uintptr_t>(error.data()));
        data[1] = static_cast<u32>(error.size());
        return 0;
    }
    bool replace = false;
    if (spec->operation == editor::Operation::Batch) {
        const auto commands = root.get("commands");
        if (!commands.words.empty() && commands.kind() == ArgumentView::Kind::Array) {
            commands.items([&](size_t, ArgumentView item) {
                const auto* step = editor::publicCommand(item.stringField("name"));
                replace = step && step->has(editor::command::ReplaceDocument);
                return !replace;
            });
        }
    }
    const bool closing = spec->has(editor::command::CloseView) && root.stringField("action") == "close";
    return editor::commandAdmission(*spec, closing, replace);
}

// One editor per WASM instance. Workers never inherit a live ticket.
static editor::CommandService commandService;
FRAME_WASM_EXPORT uint32_t frame_wasm_command_open_v1(uint32_t op, uint32_t count, uint32_t flags) {
    if (flags & ~15u) return 0;
    return commandService.open(static_cast<editor::Operation>(op), count, flags & 1, flags & 2, flags & 4, flags & 8);
}
FRAME_WASM_EXPORT uint32_t frame_wasm_command_step_v1(uint32_t ticket, uint32_t success) {
    if (success > 1) return 0;
    return static_cast<uint32_t>(commandService.step(ticket, success != 0));
}
FRAME_WASM_EXPORT uint32_t frame_wasm_command_commit_failed_v1(uint32_t ticket) {
    return static_cast<uint32_t>(commandService.commitFailed(ticket));
}
// End the lease even on a host exception. A stale close cannot release the
// next transaction. The receipt contains two full-width command indices.
FRAME_WASM_EXPORT uint64_t frame_wasm_command_close_v2(uint32_t ticket, uint32_t restored) {
    if (!commandService.owns(ticket)) return 0;
    const auto receipt = commandService.receipt(ticket, restored == 1);
    commandService.close(ticket);
    return (static_cast<uint64_t>(receipt.failedIndex + 1) << 32) | receipt.completed;
}

static std::optional<Guid128> readHashId(const u8* data) {
    const std::string_view id(reinterpret_cast<const char*>(data), 32);
    for (const char c : id) if (c >= 'A' && c <= 'F') return std::nullopt;
    return Guid128::fromHex(id);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_valid_camera_v1(const uint8_t* data, uint32_t bytes) {
    std::array<f64, 27> values;
    if (!data || bytes > sizeof(values) || bytes % sizeof(f64) || !validInputBytes(data, bytes)) return 0;
    std::memcpy(values.data(), data, bytes);
    return validCameraRecord({values.data(), bytes / sizeof(f64)});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_empty_perspective_v1(uint8_t* out, uint32_t bytes) {
    if (!out || bytes != sizeof(kEmptyPerspective) || !validInputBytes(out, bytes)) return 0;
    std::memcpy(out, kEmptyPerspective.data(), bytes);
    return bytes;
}

// Precompute every header and owner sequence once. A one-based index
// selects a field descriptor. Trailing zeros complete each fixed row.
namespace {
struct HashLayout {
    std::array<Guid128, 10> keys{};
    std::array<u8, 10> types{};
    std::array<u8, 4 * 4 + 64 * 6> rows{};
};
constexpr auto kHashLayout = [] {
    HashLayout table{};
    size_t count = 0, cursor = 0;
    const auto describe = [&](auto, Guid128 key, hash::RecordType type) {
        table.keys[count] = key;
        table.types[count++] = static_cast<u8>(type);
    };
    hash::writeDocumentHeader(true, true, describe);
    hash::writeOwnerFields(63, describe);
    const auto append = [&](auto, Guid128 key, hash::RecordType) {
        size_t i = 0;
        while (table.keys[i] != key) ++i;
        table.rows[cursor++] = static_cast<u8>(i + 1);
    };
    for (u8 layout = 0; layout < 4; ++layout) {
        cursor = layout * 4;
        hash::writeDocumentHeader(layout & 1, layout & 2, append);
    }
    for (u8 fields = 0; fields < 64; ++fields) {
        cursor = 16 + fields * 6;
        hash::writeOwnerFields(fields, append);
    }
    return table;
}();
} // namespace

// Ten (16-byte wire key, type) descriptors followed by four possible
// document headers, the 64 owner sequences and two Target records.
// The browser binds a 32-byte object ID in the second one.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_layout_v1(uint8_t* out, uint32_t bytes) {
    constexpr auto& table = kHashLayout;
    constexpr size_t size = table.keys.size() * 17 + table.rows.size() + 8 + 51;
    if (!out || bytes != size || !validInputBytes(out, bytes)) return 0;
    for (size_t i = 0; i < table.keys.size(); ++i) {
        table.keys[i].toWireBytes(out);
        out[16] = table.types[i];
        out += 17;
    }
    std::memcpy(out, table.rows.data(), table.rows.size());
    out += table.rows.size();
    std::vector<u8> record;
    record.reserve(51);
    if (!encodeTargetBlob({}, record) || record.size() != 8) return 0;
    std::memcpy(out, record.data(), record.size());
    out += record.size();
    if (!encodeTargetBlob({1, 0}, record) || record.size() != 51) return 0;
    std::memcpy(out, record.data(), record.size());
    return bytes;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_write_units_v1(uint32_t display, uint32_t rescale) {
    return hash::writeUnits(display, rescale);
}

// Rows contain type, flags, parent/matrix/pivot presence, prefix length
// and eight ASCII bytes. Only present matrices follow the aligned table.
// An explicit pivot needs one bit regardless of its value.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_owner_fields_v2(uint8_t* data, uint32_t bytes, uint32_t count) {
    constexpr uint32_t stride = 12;
    if (!data || !count || count > (UINT32_MAX - 7u) / stride) return 0;
    uint32_t cursor = (count * stride + 7u) & ~7u;
    constexpr uint32_t width = 12u * sizeof(f64);
    if (bytes < cursor || bytes > cursor + u64(count) * width || !validInputBytes(data, bytes)) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* row = data + i * stride;
        const auto present = row[2];
        if (present > 7 || row[3] > 8) return 0;
        std::array<f64, 12> local;
        if (present & 2) {
            if (bytes - cursor < width) return 0;
            std::memcpy(local.data(), data + cursor, width);
            cursor += width;
        }
        const std::string_view name(reinterpret_cast<const char*>(row + 4), row[3]);
        data[i] = hash::ownerFields(row[0], name, present & 1, row[1], (present & 2) ? &local : nullptr, present & 4);
    }
    return cursor == bytes ? count : 0;
}

// Metadata input is a series of uint16 type, uint16 payload size,
// 32 ASCII ID bytes and raw typed bytes. The adapter alone owns this
// temporary layout. Only complete HASH records reach the caller.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_records_v1(const uint8_t* data, uint32_t bytes) {
    setLastError("");
    if (!data || !bytes || bytes > 256u * 1024u || !validInputBytes(data, bytes)) {
        setLastError("Invalid HASH metadata buffer range");
        return 0;
    }
    std::vector<u8> out;
    out.reserve(bytes);
    while (bytes) {
        if (bytes < 36u) { setLastError("Truncated HASH metadata"); return 0; }
        u16 type, length;
        std::memcpy(&type, data, 2);
        std::memcpy(&length, data + 2, 2);
        auto id = readHashId(data + 4);
        if (!id || length > bytes - 36u ||
            !hash::appendHashRecord(out, *id, static_cast<hash::RecordType>(type), {data + 36, length}, true)) {
            setLastError("Invalid HASH metadata record");
            return 0;
        }
        data += 36u + length;
        bytes -= 36u + length;
    }
    return storeBytesResult(std::move(out));
}

// Each ID is 32 ASCII bytes on entry. Compact the window in place. The
// output prefix never reaches an unread ID, even for an unaligned window.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_owners_v1(uint8_t* data, uint32_t bytes) {
    if (!data || !bytes || bytes % 32 || !validInputBytes(data, bytes)) return 0;
    const bool ok = hash::writeOwnerIds({data, bytes / 2}, bytes / 32, [&](size_t i) -> std::optional<Guid128> {
        return readHashId(data + i * 32);
    });
    return ok ? bytes / 2 : 0;
}

// Positive counts retire an Undo prefix, negative counts retire Redo.
// Zero keeps both. INT32_MIN refuses a cut through a protected transfer.
FRAME_WASM_EXPORT int32_t frame_wasm_history_cut_v2(uint32_t undo, uint32_t redo,
        uint32_t keepUndo, uint32_t keepRedo, double bytes, double limit) {
    const auto size = [](double n) {
        return n >= 0 && n <= 9007199254740991. && n == std::trunc(n);
    };
    if (undo > INT32_MAX || redo > INT32_MAX || !size(bytes) || !size(limit)) return INT32_MIN;
    const auto cut = editor::historyCut({undo, keepUndo}, {redo, keepRedo},
                                        static_cast<uint64_t>(bytes), static_cast<uint64_t>(limit));
    using enum editor::HistoryAction;
    if (cut.action == Blocked) return INT32_MIN;
    const auto n = static_cast<int32_t>(cut.count);
    return cut.action == RetireRedo ? -n : n;
}

// A resource operation points at an existing host lease. The chronological
// transaction, including staging, both branches and byte-budget accounting,
// belongs to the portable JournalLedger built on HistoryJournal.
namespace {
editor::history::JournalLedger resourceLedger;
editor::solo::SoloState documentSolo;

template<typename T>
bool rdVal(const u8* data, size_t size, size_t& off, T& out) {
    if (off > size || sizeof(T) > size - off) return false;
    std::memcpy(&out, data + off, sizeof(T));
    off += sizeof(T);
    return true;
}

template<typename T>
void wrVal(std::vector<u8>& out, const T& val) {
    const size_t at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &val, sizeof(T));
}

void wrBytes(std::vector<u8>& out, const void* src, size_t n) {
    if (!n) return;
    const size_t at = out.size();
    out.resize(at + n);
    std::memcpy(out.data() + at, src, n);
}

void wrPadAlign(std::vector<u8>& out, size_t align) {
    while (out.size() % align) out.push_back(0u);
}

} // namespace

// Zero-JSON binary transaction journal & unified byte-budget ledger.
// Returns a bytes handle (> 0) on success, or 0 with lastError on stale/invalid input.
FRAME_WASM_EXPORT uint32_t frame_wasm_journal_v2(uint32_t cmd, const uint8_t* inPtr, uint32_t inBytes) {
    enum JournalCmd : u32 {
        ConfigureBudget = 0u,
        Status          = 1u,
        Record          = 2u,
        BeginAtomic     = 3u,
        CommitAtomic    = 4u,
        Pending         = 5u,
        CancelAtomic    = 6u,
        Clear           = 7u,
        Plan            = 8u,
        AdmitTransfer   = 9u,
        Complete        = 10u,
        Retire          = 11u,
        Trim            = 12u,
        UpdateBytes     = 13u,
        JoinSnapshots   = 14u,
        KeepRedo        = 15u,
        DropRedo        = 16u,
        Last            = 17u,
        SetReservations  = 18u,
        KeepRedoEntries  = 19u,
    };
    setLastError("");
    if ((inBytes && !inPtr) || !validInputBytes(inPtr, inBytes)) {
        setLastError("Invalid journal input buffer");
        return 0u;
    }
    size_t off = 0u;
    std::vector<u8> out;
    auto& ledger = resourceLedger;

    switch (cmd) {
    case ConfigureBudget: {
        u64 totalLimit = 0, uiLimit = 0, slotOverhead = 0, hyst = 0;
        if (inBytes != 32u || !rdVal(inPtr, inBytes, off, totalLimit) ||
            !rdVal(inPtr, inBytes, off, uiLimit) || !rdVal(inPtr, inBytes, off, slotOverhead) ||
            !rdVal(inPtr, inBytes, off, hyst)) {
            setLastError("Invalid journal ConfigureBudget payload");
            return 0u;
        }
        ledger.configure({totalLimit, uiLimit, slotOverhead, hyst});
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case Status: {
        if (inBytes != 0u) { setLastError("Unexpected Status input"); return 0u; }
        const auto st = ledger.status();
        out.reserve(80u);
        wrVal<u64>(out, st.undoDepth);
        wrVal<u64>(out, st.redoDepth);
        wrVal<u32>(out, st.lastUndo);
        wrVal<u32>(out, st.lastRedo);
        wrVal<u64>(out, st.undoBytes);
        wrVal<u64>(out, st.redoBytes);
        wrVal<u64>(out, st.pendingBytes);
        wrVal<u64>(out, st.uiBytes);
        wrVal<u64>(out, st.totalLimit);
        wrVal<u64>(out, st.uiLimit);
        wrVal<u32>(out, st.failed ? 1u : 0u);
        wrVal<u32>(out, ledger.recording() ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    case Record: {
        u32 storage = 0u, pad = 0u;
        u64 bytes = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, storage) ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u || !rdVal(inPtr, inBytes, off, bytes)) {
            setLastError("Invalid journal Record payload");
            return 0u;
        }
        const u64 seq = ledger.record(static_cast<editor::history::HistoryStorage>(storage), bytes);
        if (!seq) { setLastError("Stale history transaction"); return 0u; }
        wrVal<u64>(out, seq);
        return storeBytesResult(std::move(out));
    }
    case BeginAtomic: {
        u32 calls = 0u, pad = 0u;
        u64 extraReserve = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, calls) ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u || !rdVal(inPtr, inBytes, off, extraReserve)) {
            setLastError("Invalid journal BeginAtomic payload");
            return 0u;
        }
        if (!ledger.beginAtomic(calls, extraReserve)) {
            setLastError("Cannot reserve atomic history");
            return 0u;
        }
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case CommitAtomic: {
        u64 scratch = 0u;
        if (inBytes != 0u && (inBytes != 8u || !rdVal(inPtr, inBytes, off, scratch))) {
            setLastError("Invalid journal CommitAtomic payload");
            return 0u;
        }
        const int64_t count = ledger.commitAtomic(scratch);
        if (count < 0) {
            setLastError("Cannot reserve atomic history for commit");
            return 0u;
        }
        wrVal<u64>(out, static_cast<u64>(count));
        return storeBytesResult(std::move(out));
    }
    case Pending: {
        if (inBytes != 0u) { setLastError("Unexpected Pending input"); return 0u; }
        const int64_t count = ledger.pendingCount();
        if (count < 0) { setLastError("Stale history transaction"); return 0u; }
        wrVal<u64>(out, static_cast<u64>(count));
        return storeBytesResult(std::move(out));
    }
    case CancelAtomic: {
        if (inBytes != 0u || !ledger.cancelAtomic()) {
            setLastError("Stale history transaction");
            return 0u;
        }
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case Clear: {
        if (inBytes != 0u) { setLastError("Unexpected Clear input"); return 0u; }
        ledger.clear();
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case Plan: {
        u32 back = 0u, pad = 0u;
        u64 recover = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, back) || back > 1u ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u || !rdVal(inPtr, inBytes, off, recover) ||
            recover > UINT32_MAX) {
            setLastError("Invalid journal Plan payload");
            return 0u;
        }
        std::vector<editor::history::LedgerPlanStep> steps;
        u64 serial = 0u, group = 0u;
        if (!ledger.plan(back != 0u, static_cast<size_t>(recover), steps, serial, group)) {
            setLastError("Stale history transaction");
            return 0u;
        }
        out.reserve(24u + steps.size() * 16u);
        wrVal<u64>(out, serial);
        wrVal<u64>(out, group);
        wrVal<u32>(out, static_cast<u32>(steps.size()));
        wrVal<u32>(out, 0u);
        for (const auto& s : steps) {
            wrVal<u64>(out, s.id);
            wrVal<u32>(out, static_cast<u32>(s.lane));
            wrVal<u32>(out, 0u);
        }
        return storeBytesResult(std::move(out));
    }
    case AdmitTransfer: {
        u32 back = 0u, pad = 0u;
        u64 incomingUi = 0u, fixedBytes = 0u;
        if (inBytes != 24u || !rdVal(inPtr, inBytes, off, back) || back > 1u ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u ||
            !rdVal(inPtr, inBytes, off, incomingUi) || !rdVal(inPtr, inBytes, off, fixedBytes)) {
            setLastError("Invalid journal AdmitTransfer payload");
            return 0u;
        }
        wrVal<u32>(out, ledger.admitTransfer(back != 0u, incomingUi, fixedBytes) ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    case Complete: {
        u32 back = 0u, pad = 0u;
        u64 serial = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, back) || back > 1u ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u || !rdVal(inPtr, inBytes, off, serial)) {
            setLastError("Invalid journal Complete payload");
            return 0u;
        }
        if (!ledger.complete(back != 0u, serial)) {
            setLastError("Stale history transaction");
            return 0u;
        }
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case Retire: {
        u32 back = 0u, pad = 0u;
        u64 id = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, back) || back > 1u ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u || !rdVal(inPtr, inBytes, off, id)) {
            setLastError("Invalid journal Retire payload");
            return 0u;
        }
        const u64 through = ledger.retireById(back != 0u, id);
        if (!through) { setLastError("Stale history transaction"); return 0u; }
        wrVal<u64>(out, through);
        return storeBytesResult(std::move(out));
    }
    case Trim: {
        u32 keepUndo = 0u, keepRedo = 0u;
        u64 externalBytes = 0u, reservedBytes = 0u;
        if (inBytes != 24u || !rdVal(inPtr, inBytes, off, keepUndo) || !rdVal(inPtr, inBytes, off, keepRedo) ||
            !rdVal(inPtr, inBytes, off, externalBytes) || !rdVal(inPtr, inBytes, off, reservedBytes)) {
            setLastError("Invalid journal Trim payload");
            return 0u;
        }
        std::vector<editor::history::EvictionCut> cuts;
        ledger.trim(keepUndo, keepRedo, externalBytes, reservedBytes, cuts);
        out.reserve(8u + cuts.size() * 16u);
        wrVal<u32>(out, static_cast<u32>(cuts.size()));
        wrVal<u32>(out, 0u);
        for (const auto& c : cuts) {
            wrVal<u32>(out, c.fromUndo ? 1u : 0u);
            wrVal<u32>(out, c.count);
            wrVal<u64>(out, c.throughSeq);
        }
        return storeBytesResult(std::move(out));
    }
    case UpdateBytes: {
        u32 back = 0u, pad = 0u;
        u64 seq = 0u, totalB = 0u, uiB = 0u;
        if (inBytes != 32u || !rdVal(inPtr, inBytes, off, back) || back > 1u ||
            !rdVal(inPtr, inBytes, off, pad) || pad != 0u ||
            !rdVal(inPtr, inBytes, off, seq) || !rdVal(inPtr, inBytes, off, totalB) ||
            !rdVal(inPtr, inBytes, off, uiB)) {
            setLastError("Invalid journal UpdateBytes payload");
            return 0u;
        }
        if (!ledger.updateEntryBytes(back != 0u, seq, totalB, uiB)) {
            setLastError("Stale history transaction");
            return 0u;
        }
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case JoinSnapshots: {
        u64 id = 0u;
        if (inBytes != 8u || !rdVal(inPtr, inBytes, off, id)) {
            setLastError("Invalid journal JoinSnapshots payload");
            return 0u;
        }
        wrVal<u32>(out, ledger.joinSnapshots(id) ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    case KeepRedo: {
        if (inBytes != 0u) { setLastError("Unexpected KeepRedo input"); return 0u; }
        wrVal<u64>(out, ledger.keepRedoUiCount());
        return storeBytesResult(std::move(out));
    }
    case DropRedo: {
        if (inBytes != 0u || !ledger.dropRedo()) {
            setLastError("Stale history transaction");
            return 0u;
        }
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case Last: {
        if (inBytes != 0u) { setLastError("Unexpected Last input"); return 0u; }
        wrVal<u64>(out, ledger.lastSerial());
        return storeBytesResult(std::move(out));
    }
    case SetReservations: {
        u64 reservedB = 0u, externalB = 0u;
        if (inBytes != 16u || !rdVal(inPtr, inBytes, off, reservedB) ||
            !rdVal(inPtr, inBytes, off, externalB)) {
            setLastError("Invalid journal SetReservations payload");
            return 0u;
        }
        ledger.setReservations(reservedB, externalB);
        wrVal<u32>(out, 1u);
        return storeBytesResult(std::move(out));
    }
    case KeepRedoEntries: {
        if (inBytes != 0u) { setLastError("Unexpected KeepRedoEntries input"); return 0u; }
        wrVal<u32>(out, ledger.keepRedoEntryCount());
        return storeBytesResult(std::move(out));
    }
    default:
        setLastError("Unknown journal command");
        return 0u;
    }
}

// One UTF-8 span of (u8 kind, u32 byte length, utf8 text) tokens per batch.
// Compiles every reference path into BatchPathSegments and computes exact
// writeCount + lastUse[] in one portable C++ pass (zero JSON, no mutation).
FRAME_WASM_EXPORT uint32_t frame_wasm_batch_plan_v4(const uint8_t* data, uint32_t size, uint32_t atomic) {
    setLastError("");
    auto failPlan = [&](std::string_view msg) -> uint32_t {
        std::vector<u8> out;
        out.reserve(8u + msg.size());
        wrVal<u32>(out, 1u);
        wrVal<u32>(out, static_cast<u32>(msg.size()));
        wrBytes(out, msg.data(), msg.size());
        return storeBytesResult(std::move(out));
    };
    constexpr std::string_view bad = "Invalid batch token stream";
    if (atomic > 1u || !data || !size || !validInputBytes(data, size)) return failPlan(bad);

    editor::BatchSymbols symbols;
    uint32_t stepCount = 0u;
    bool aliasAllowed = false;
    std::vector<u32> lastUse;
    struct CompiledRefOut {
        editor::BatchBinding binding{};
        std::vector<editor::BatchPathSegment> segs;
    };
    std::vector<CompiledRefOut> refs;

    const u8* cur = data;
    uint32_t rem = size;
    while (rem) {
        if (rem < 5u) return failPlan(bad);
        const auto kind = static_cast<editor::Token>(cur[0]);
        uint32_t length = 0u;
        std::memcpy(&length, cur + 1, 4u);
        if (length > rem - 5u) return failPlan(bad);
        const std::string_view text(reinterpret_cast<const char*>(cur + 5u), length);
        if (kind == editor::Token::Alias && !aliasAllowed) return failPlan(bad);
        aliasAllowed = (kind == editor::Token::Command);
        if (aliasAllowed) {
            if (stepCount == UINT32_MAX) return failPlan(bad);
            ++stepCount;
            lastUse.push_back(0u);
        }
        if (!stepCount) return failPlan(bad);
        if (kind == editor::Token::Reference) {
            CompiledRefOut cr{};
            if (const char* err = symbols.compilePath(text, stepCount - 1u, &cr.binding, cr.segs)) {
                return failPlan(err);
            }
            if (cr.binding.source < lastUse.size()) lastUse[cr.binding.source] = stepCount - 1u;
            refs.push_back(std::move(cr));
        } else {
            if (const char* err = symbols.validate(kind, text, stepCount - 1u, atomic != 0u, nullptr)) {
                return failPlan(err);
            }
        }
        rem -= 5u + length;
        cur += 5u + length;
    }
    if (!stepCount) return failPlan(bad);

    std::vector<u8> out;
    out.reserve(16u + stepCount * 4u + refs.size() * 28u);
    wrVal<u32>(out, 0u);
    wrVal<u32>(out, static_cast<u32>(symbols.writes));
    wrVal<u32>(out, stepCount);
    wrVal<u32>(out, static_cast<u32>(refs.size()));
    for (u32 lu : lastUse) wrVal<u32>(out, lu);
    for (const auto& cr : refs) {
        wrVal<u32>(out, cr.binding.source);
        wrVal<u32>(out, cr.binding.keyLength);
        wrVal<u32>(out, static_cast<u32>(cr.segs.size()));
        for (const auto& s : cr.segs) {
            wrVal<u32>(out, s.offset);
            wrVal<u32>(out, s.length);
            wrVal<u32>(out, s.arrayIndex);
            wrVal<u32>(out, s.flags);
        }
    }
    return storeBytesResult(std::move(out));
}

// Validate, strip no-ops and encode a compact FHB\x01 history batch.
// kind == 0: input is already a raw FHB\x01 container (normalized/validated).
// kind in 1..4: input is [u16 flags, u16 pad(0), u8 recordPayload...].
// Returns empty bytes handle (len==0) on no-op, non-empty FHB\x01 on change, 0 on error.
FRAME_WASM_EXPORT uint32_t frame_wasm_history_pack_v1(uint32_t kind, const uint8_t* inPtr, uint32_t inBytes) {
    setLastError("");
    if (!inPtr || !inBytes || !validInputBytes(inPtr, inBytes)) {
        setLastError("Invalid history pack buffer");
        return 0u;
    }
    editor::history::HistoryBatch decoded{};
    if (kind == 0u) {
        if (!editor::history::decodeHistoryBatch({inPtr, inBytes}, decoded)) {
            setLastError("Invalid history batch container");
            return 0u;
        }
    } else if (kind >= 1u && kind <= 4u) {
        if (inBytes < 4u) { setLastError("Truncated history record"); return 0u; }
        u16 flags = 0u, pad = 0u;
        std::memcpy(&flags, inPtr, 2u);
        std::memcpy(&pad, inPtr + 2u, 2u);
        if (pad != 0u) { setLastError("Invalid history record padding"); return 0u; }
        const u32 bodyLen = inBytes - 4u;
        std::vector<u8> wrapped;
        wrapped.reserve(24u + ((bodyLen + 7u) & ~7u));
        wrVal<u32>(wrapped, editor::history::kHistoryBatchMagic);
        wrVal<u32>(wrapped, static_cast<u32>(editor::history::kHistoryBatchVersion) | (1u << (7u + kind)));
        wrVal<u32>(wrapped, 1u);
        wrVal<u32>(wrapped, 0u);
        wrVal<u16>(wrapped, static_cast<u16>(kind));
        wrVal<u16>(wrapped, flags);
        wrVal<u32>(wrapped, bodyLen);
        wrBytes(wrapped, inPtr + 4u, bodyLen);
        wrPadAlign(wrapped, 8u);
        if (!editor::history::decodeHistoryBatch(wrapped, decoded)) {
            setLastError("Invalid history record payload");
            return 0u;
        }
    } else {
        setLastError("Unknown history record kind");
        return 0u;
    }

    editor::history::HistoryBatch planned{};
    const auto st = editor::history::planHistoryBatch(decoded, planned);
    if (st == editor::history::Status::NoOp) {
        return storeBytesResult(std::vector<u8>{});
    }
    if (st != editor::history::Status::Ok) {
        setLastError(editor::history::statusMessage(st));
        return 0u;
    }
    std::vector<u8> out;
    if (!editor::history::encodeHistoryBatch(planned, out)) {
        setLastError("Failed to encode history batch");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Validate an FHB\x01 history batch against live host observations and emit
// resolved bidirectional target instructions. Rejects stale state before write.
// Input: [u32 blobLen, u32 obsCount, u8 blob[blobLen], pad8,
//         obsCount * { u8 obsKind(1=Param,2=Mat), u8 exists, u8 type, u8 pad(0),
//                      u32 nameLen, u8 guid[16], utf8 name[nameLen], pad4 }]
FRAME_WASM_EXPORT uint32_t frame_wasm_history_replay_v1(const uint8_t* inPtr, uint32_t inBytes, uint32_t inverse) {
    setLastError("");
    if (inverse > 1u || !inPtr || inBytes < 8u || !validInputBytes(inPtr, inBytes)) {
        setLastError("Invalid history replay input");
        return 0u;
    }
    size_t off = 0u;
    u32 blobLen = 0u, obsCount = 0u;
    if (!rdVal(inPtr, inBytes, off, blobLen) || !rdVal(inPtr, inBytes, off, obsCount) ||
        blobLen > inBytes - off) {
        setLastError("Invalid history replay header");
        return 0u;
    }
    editor::history::HistoryBatch batch{};
    if (!editor::history::decodeHistoryBatch({inPtr + off, blobLen}, batch)) {
        setLastError("Invalid history batch blob");
        return 0u;
    }
    off += blobLen;
    while (off % 8u) {
        if (off >= inBytes || inPtr[off] != 0u) { setLastError("Invalid history replay alignment"); return 0u; }
        ++off;
    }

    struct ObsEntry {
        u8 kind = 0u;
        bool exists = false;
        u8 type = 0u;
        Guid128 guid{};
        std::string name;
    };
    if (static_cast<u64>(obsCount) * 24u > static_cast<u64>(inBytes - off)) {
        setLastError("Invalid history observation count");
        return 0u;
    }
    std::vector<ObsEntry> obs;
    obs.reserve(obsCount);
    for (u32 i = 0u; i < obsCount; ++i) {
        u8 okind = 0u, exists = 0u, otype = 0u, pad = 0u;
        u32 nlen = 0u;
        if (!rdVal(inPtr, inBytes, off, okind) || !rdVal(inPtr, inBytes, off, exists) ||
            !rdVal(inPtr, inBytes, off, otype) || !rdVal(inPtr, inBytes, off, pad) ||
            pad != 0u || exists > 1u || !rdVal(inPtr, inBytes, off, nlen) ||
            16u > inBytes - off) {
            setLastError("Invalid history observation header");
            return 0u;
        }
        ObsEntry e{};
        e.kind = okind;
        e.exists = (exists != 0u);
        e.type = otype;
        e.guid = Guid128::fromWireBytes(inPtr + off);
        off += 16u;
        if (nlen > inBytes - off) { setLastError("Truncated history observation name"); return 0u; }
        e.name.assign(reinterpret_cast<const char*>(inPtr + off), nlen);
        off += nlen;
        while (off % 4u) {
            if (off >= inBytes || inPtr[off] != 0u) { setLastError("Invalid history observation padding"); return 0u; }
            ++off;
        }
        obs.push_back(std::move(e));
    }
    if (off != inBytes) {
        setLastError("Trailing bytes in history replay input");
        return 0u;
    }

    auto findObs = [&](u8 kind, Guid128 guid) -> ObsEntry* {
        for (auto& e : obs) {
            if (e.kind == kind && e.guid == guid) return &e;
        }
        return nullptr;
    };

    const bool inv = (inverse != 0u);
    std::vector<u8> out;
    out.reserve(64u + blobLen);
    wrVal<u32>(out, static_cast<u32>(batch.records.size()));
    wrVal<u32>(out, 0u);

    for (size_t idx = 0u; idx < batch.records.size(); ++idx) {
        const size_t ri = inv ? (batch.records.size() - 1u - idx) : idx;
        const auto& rec = batch.records[ri];
        u16 rkind = 0u;
        u16 rflags = 0u;
        std::vector<u8> body;

        if (const auto* se = std::get_if<editor::history::SelectionEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::Selection);
            const bool apply = inv ? ((se->modeFlags & editor::history::kSelApplyUndo) != 0u)
                                   : ((se->modeFlags & editor::history::kSelApplyRedo) != 0u);
            const auto& ordered = inv ? se->beforeOrdered : se->afterOrdered;
            const Guid128 primary = inv ? se->beforePrimary : se->afterPrimary;
            const u8 customMode = static_cast<u8>((se->modeFlags & editor::history::kSelWasCustomMask) >>
                                                  editor::history::kSelWasCustomShift);
            wrVal<u8>(body, apply ? 1u : 0u);
            wrVal<u8>(body, customMode);
            wrVal<u16>(body, 0u);
            wrVal<u32>(body, static_cast<u32>(ordered.size()));
            wrVal<u32>(body, static_cast<u32>(se->keys.size()));
            u8 gbuf[16];
            primary.toWireBytes(gbuf);
            wrBytes(body, gbuf, 16u);
            for (const auto& g : ordered) {
                g.toWireBytes(gbuf);
                wrBytes(body, gbuf, 16u);
            }
            for (const auto& k : se->keys) {
                k.owner.toWireBytes(gbuf);
                wrBytes(body, gbuf, 16u);
                wrVal<i32>(body, inv ? k.before : k.after);
            }
        } else if (const auto* ro = std::get_if<editor::history::RowOrderEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::RowOrder);
            u8 tf = 0u;
            if (ro->flags & editor::history::kRowOrderHasCustom) {
                tf |= 1u;
                const bool cv = inv ? ((ro->flags & editor::history::kRowOrderBeforeCustom) != 0u)
                                    : ((ro->flags & editor::history::kRowOrderAfterCustom) != 0u);
                if (cv) tf |= 2u;
            }
            if (ro->flags & editor::history::kRowOrderHasFold) {
                tf |= 4u;
                const bool fv = inv ? ((ro->flags & editor::history::kRowOrderBeforeFolded) != 0u)
                                    : ((ro->flags & editor::history::kRowOrderAfterFolded) != 0u);
                if (fv) tf |= 8u;
            }
            wrVal<u8>(body, tf);
            wrVal<u8>(body, 0u);
            wrVal<u16>(body, 0u);
            wrVal<u32>(body, static_cast<u32>(ro->keys.size()));
            u8 gbuf[16];
            ro->foldOwner.toWireBytes(gbuf);
            wrBytes(body, gbuf, 16u);
            for (const auto& k : ro->keys) {
                k.owner.toWireBytes(gbuf);
                wrBytes(body, gbuf, 16u);
                wrVal<i32>(body, inv ? k.before : k.after);
            }
        } else if (const auto* pe = std::get_if<editor::history::ParamDeltaEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::ParamDelta);
            ObsEntry* ob = findObs(1u, pe->owner);
            editor::history::LiveParamState live{};
            if (ob) { live.exists = ob->exists; live.type = ob->type; live.name = ob->name; }
            editor::history::ParamTarget tgt{};
            const auto st = editor::history::resolveParamDelta(*pe, live, inv, tgt);
            if (st != editor::history::Status::Ok) {
                setLastError(editor::history::statusMessage(st));
                return 0u;
            }
            if (ob) {
                ob->type = tgt.targetType;
                if (tgt.flags & editor::history::kParamHasName) ob->name.assign(tgt.name);
            }
            u8 gbuf[16];
            tgt.owner.toWireBytes(gbuf);
            wrBytes(body, gbuf, 16u);
            wrVal<u32>(body, tgt.flags);
            wrVal<u8>(body, tgt.targetType);
            wrVal<u8>(body, tgt.hasField ? 1u : 0u);
            wrVal<u16>(body, 0u);
            wrVal<u32>(body, static_cast<u32>(tgt.name.size()));
            wrVal<u32>(body, static_cast<u32>(tgt.paramsFv.size()));
            wrVal<u32>(body, static_cast<u32>(tgt.splineBlob.size()));
            wrBytes(body, tgt.name.data(), tgt.name.size());
            wrBytes(body, tgt.paramsFv.data(), tgt.paramsFv.size());
            wrBytes(body, tgt.splineBlob.data(), tgt.splineBlob.size());
            if (tgt.flags & editor::history::kParamHasFieldEntry) {
                wrVal<u32>(body, static_cast<u32>(tgt.fieldName.size()));
                wrBytes(body, tgt.fieldName.data(), tgt.fieldName.size());
                if (tgt.hasField) {
                    wrVal<u32>(body, static_cast<u32>(tgt.fieldKind.size()));
                    wrVal<u32>(body, static_cast<u32>(tgt.fieldStr.size()));
                    wrVal<f64>(body, tgt.fieldNum);
                    wrVal<u8>(body, tgt.fieldBool ? 1u : 0u);
                    wrBytes(body, tgt.fieldKind.data(), tgt.fieldKind.size());
                    wrBytes(body, tgt.fieldStr.data(), tgt.fieldStr.size());
                }
            }
        } else if (const auto* me = std::get_if<editor::history::MaterialDeltaEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::MaterialDelta);
            rflags = static_cast<u16>(me->opKind);
            ObsEntry* ob = findObs(2u, me->targetGuid);
            editor::history::LiveMaterialState live{};
            if (ob) { live.exists = ob->exists; live.name = ob->name; }
            editor::history::MaterialTarget tgt{};
            const auto st = editor::history::resolveMaterialDelta(*me, live, inv, tgt);
            if (st != editor::history::Status::Ok) {
                setLastError(editor::history::statusMessage(st));
                return 0u;
            }
            if (ob && tgt.opKind == editor::history::MaterialOpKind::Rename) {
                ob->name.assign(tgt.name);
            }
            u8 gbuf[16];
            wrVal<u8>(body, static_cast<u8>(tgt.opKind));
            wrVal<u8>(body, (tgt.opKind == editor::history::MaterialOpKind::HiddenCards ? (tgt.hidden ? 1u : 0u)
                           : (tgt.hasSurface ? 1u : 0u)));
            wrVal<u16>(body, 0u);
            tgt.targetGuid.toWireBytes(gbuf);
            wrBytes(body, gbuf, 16u);
            switch (tgt.opKind) {
            case editor::history::MaterialOpKind::Rename:
                wrVal<u32>(body, static_cast<u32>(tgt.name.size()));
                wrBytes(body, tgt.name.data(), tgt.name.size());
                break;
            case editor::history::MaterialOpKind::AssignBase:
                tgt.matUid.toWireBytes(gbuf);
                wrBytes(body, gbuf, 16u);
                wrVal<u32>(body, tgt.matIdx);
                break;
            case editor::history::MaterialOpKind::HiddenCards:
                wrVal<u32>(body, static_cast<u32>(tgt.cardTextureUids.size()));
                for (const auto& g : tgt.cardTextureUids) {
                    g.toWireBytes(gbuf);
                    wrBytes(body, gbuf, 16u);
                }
                break;
            case editor::history::MaterialOpKind::NamedSurface:
                wrVal<u32>(body, static_cast<u32>(tgt.name.size()));
                wrVal<u32>(body, static_cast<u32>(tgt.cells.size()));
                wrVal<u32>(body, static_cast<u32>(tgt.cellKeys.size()));
                wrBytes(body, tgt.name.data(), tgt.name.size());
                for (u32 c : tgt.cells) wrVal<u32>(body, c);
                for (const auto& ck : tgt.cellKeys) {
                    wrVal<u32>(body, static_cast<u32>(ck.size()));
                    wrBytes(body, ck.data(), ck.size());
                }
                break;
            }
        }
        wrVal<u16>(out, rkind);
        wrVal<u16>(out, rflags);
        wrVal<u32>(out, static_cast<u32>(body.size()));
        wrBytes(out, body.data(), body.size());
        wrPadAlign(out, 8u);
    }
    return storeBytesResult(std::move(out));
}

// Input paths and a single changed parent/local record. No mutable memory
// survives the call, including on invalid input and unchanged parenting.
// A caller-owned packed frame followed by the six journal coordinates.
// Planning appends a packed parent and the three local pivot coordinates.
namespace {
Mat4d positionFrame(const double* src) {
    Mat4d frame{};
    for (unsigned k = 0; k < 4; ++k)
        std::memcpy(frame.m + 4 * k, src + 3 * k, 3 * sizeof(double));
    return frame;
}
bool positionSpan(double* words, size_t count) {
    return words && !(reinterpret_cast<uintptr_t>(words) % alignof(double)) &&
           validInputBytes(words, count * sizeof(double));
}
}

FRAME_WASM_EXPORT uint32_t frame_wasm_creation_catalog_v1() {
    setLastError("");
    const auto specs = editor::creation::allTypeSpecs();
    std::vector<u8> out;
    out.reserve(4096);
    auto pushU8 = [&](u8 v) { out.push_back(v); };
    auto pushU16 = [&](u16 v) {
        const size_t at = out.size();
        out.resize(at + 2u);
        std::memcpy(out.data() + at, &v, 2u);
    };
    auto pushU32 = [&](u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    };
    auto pushF64 = [&](f64 v) {
        const size_t at = out.size();
        out.resize(at + 8u);
        std::memcpy(out.data() + at, &v, 8u);
    };
    auto pushStr = [&](std::string_view s) {
        const size_t at = out.size();
        out.resize(at + s.size());
        if (!s.empty()) std::memcpy(out.data() + at, s.data(), s.size());
    };

    pushU32(static_cast<u32>(specs.size()));
    for (const auto& sp : specs) {
        pushU8(static_cast<u8>(sp.type));
        pushU8(static_cast<u8>(sp.pivotPolicy));
        pushU16(0u);
        pushU32(sp.flags);
        pushU16(static_cast<u16>(sp.key.size()));
        pushU16(static_cast<u16>(sp.defaultName.size()));
        pushStr(sp.key);
        pushStr(sp.defaultName);
        const auto defs = editor::creation::creationDefaultsForType(sp.type);
        pushU32(static_cast<u32>(defs.size()));
        for (const auto& d : defs) {
            u8 kindCode = 0u;
            switch (d.kind) {
            case editor::fields::ValueKind::Number:  kindCode = 0u; break;
            case editor::fields::ValueKind::Boolean: kindCode = 1u; break;
            case editor::fields::ValueKind::String:  kindCode = 2u; break;
            case editor::fields::ValueKind::Enum:    kindCode = 3u; break;
            }
            pushU8(kindCode);
            pushU8(d.boolVal ? 1u : 0u);
            pushU16(static_cast<u16>(d.key.size()));
            pushStr(d.key);
            if (kindCode == 0u) {
                pushF64(d.numVal);
            } else if (kindCode == 2u || kindCode == 3u) {
                pushU16(static_cast<u16>(d.strVal.size()));
                pushStr(d.strVal);
            }
        }
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_validate_params_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    if (!data || bytes < 20u || !validInputBytes(data, bytes)) {
        setLastError("Invalid parameter validation packet");
        return 0u;
    }
    auto readU32 = [&](size_t& cur, u32& v) -> bool {
        if (cur > bytes || bytes - cur < 4u) return false;
        std::memcpy(&v, data + cur, 4u);
        cur += 4u;
        return true;
    };
    auto readF64 = [&](size_t& cur, f64& v) -> bool {
        if (cur > bytes || bytes - cur < 8u) return false;
        std::memcpy(&v, data + cur, 8u);
        cur += 8u;
        return true;
    };

    size_t cur = 0u;
    u32 modeRaw = 0u, capFlags = 0u, typeKeyLen = 0u, baseLen = 0u, patchLen = 0u;
    if (!readU32(cur, modeRaw) || !readU32(cur, capFlags) ||
        !readU32(cur, typeKeyLen) || !readU32(cur, baseLen) || !readU32(cur, patchLen) ||
        modeRaw > 2u || (capFlags & ~7u) != 0u ||
        ((capFlags & 2u) != 0u && (capFlags & 1u) == 0u) || typeKeyLen == 0u) {
        setLastError("Invalid parameter validation header");
        return 0u;
    }

    editor::creation::CapacityContext cap{};
    if ((capFlags & 1u) != 0u) {
        cap.hasPatch = true;
        cap.patchHasUv = (capFlags & 2u) != 0u;
        if (!readU32(cur, cap.patchCells) || !readU32(cur, cap.patchEdges) || !readU32(cur, cap.patchVertices)) {
            setLastError("Truncated patch capacity header");
            return 0u;
        }
    }
    if ((capFlags & 4u) != 0u) {
        cap.hasUnite = true;
        if (!readF64(cur, cap.uniteDx) || !readF64(cur, cap.uniteDy) ||
            !readF64(cur, cap.uniteDz) || !readU32(cur, cap.uniteBindingBytes)) {
            setLastError("Truncated unite capacity header");
            return 0u;
        }
    }
    if (static_cast<u64>(typeKeyLen) + static_cast<u64>(baseLen) + static_cast<u64>(patchLen) !=
        static_cast<u64>(bytes - cur)) {
        setLastError("Mismatched parameter validation packet length");
        return 0u;
    }

    const std::string_view typeKey(reinterpret_cast<const char*>(data + cur), typeKeyLen);
    cur += typeKeyLen;

    hash::FrameValue baseVal;
    const hash::FrameValue* basePtr = nullptr;
    if (baseLen > 0u) {
        std::string err;
        if (!hash::decodeFrameValue({data + cur, baseLen}, baseVal, &err) ||
            baseVal.kind != hash::FrameValue::Kind::Object) {
            setLastError("Invalid base FrameValue payload");
            return 0u;
        }
        basePtr = &baseVal;
        cur += baseLen;
    }

    hash::FrameValue patchVal = hash::FrameValue::makeObject();
    if (patchLen > 0u) {
        std::string err;
        if (!hash::decodeFrameValue({data + cur, patchLen}, patchVal, &err) ||
            patchVal.kind != hash::FrameValue::Kind::Object) {
            setLastError("Invalid patch FrameValue payload");
            return 0u;
        }
        cur += patchLen;
    }

    editor::creation::ParamValidationResult res;
    const auto objType = editor::creation::parseCanonicalType(typeKey);
    if (objType == editor::creation::ObjectType::Unknown) {
        res.status = editor::creation::ParamStatus::UnsupportedType;
        res.errorCode = "UNSUPPORTED";
        res.errorMessage = "Unsupported object type: " + std::string(typeKey);
    } else {
        editor::creation::validateAndNormalizeParams(
            objType, basePtr, patchVal, static_cast<editor::creation::ParamMode>(modeRaw), cap, res);
    }

    std::vector<u8> normBytes, effBytes;
    if (res.status == editor::creation::ParamStatus::Ok) {
        std::string err;
        if (!hash::encodeFrameValue(res.normalizedPatch, normBytes, &err) ||
            !hash::encodeFrameValue(res.effectiveParams, effBytes, &err)) {
            setLastError("Failed to encode validated parameters");
            return 0u;
        }
    }

    const std::string_view codeSv = res.errorCode ? std::string_view(res.errorCode) : std::string_view{};
    const std::string_view msgSv = res.errorMessage;
    std::vector<u8> out;
    out.reserve(24u + codeSv.size() + msgSv.size() + normBytes.size() + effBytes.size() + (res.hasHardware ? 256u : 0u));
    auto pushU16 = [&](u16 v) {
        const size_t at = out.size();
        out.resize(at + 2u);
        std::memcpy(out.data() + at, &v, 2u);
    };
    auto pushU32 = [&](u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    };
    auto pushF64 = [&](f64 v) {
        const size_t at = out.size();
        out.resize(at + 8u);
        std::memcpy(out.data() + at, &v, 8u);
    };
    auto pushSpan = [&](const void* p, size_t n) {
        if (!n) return;
        const size_t at = out.size();
        out.resize(at + n);
        std::memcpy(out.data() + at, p, n);
    };

    pushU32(static_cast<u32>(res.status));
    pushU32(res.hasHardware ? 1u : 0u);
    pushU32(static_cast<u32>(codeSv.size()));
    pushU32(static_cast<u32>(msgSv.size()));
    pushU32(static_cast<u32>(normBytes.size()));
    pushU32(static_cast<u32>(effBytes.size()));
    pushSpan(codeSv.data(), codeSv.size());
    pushSpan(msgSv.data(), msgSv.size());
    pushSpan(normBytes.data(), normBytes.size());
    pushSpan(effBytes.data(), effBytes.size());

    if (res.hasHardware) {
        pushU16(static_cast<u16>(res.hardware.type.size()));
        pushU16(static_cast<u16>(res.hardware.size.size()));
        pushF64(res.hardware.lengthMm);
        pushU32(static_cast<u32>(res.hardware.types.size()));
        pushU32(static_cast<u32>(res.hardware.sizes.size()));
        pushU32(static_cast<u32>(res.hardware.lengths.size()));
        pushSpan(res.hardware.type.data(), res.hardware.type.size());
        pushSpan(res.hardware.size.data(), res.hardware.size.size());
        for (const auto& t : res.hardware.types) {
            pushU16(static_cast<u16>(t.size()));
            pushSpan(t.data(), t.size());
        }
        for (const auto& s : res.hardware.sizes) {
            pushU16(static_cast<u16>(s.size()));
            pushSpan(s.data(), s.size());
        }
        for (f64 len : res.hardware.lengths) pushF64(len);
    }

    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_creation_placement_v1(
    const uint8_t* data, u32 bytes, double* outFrames24, uint32_t* outFlags) {
    if (!data || bytes != 304u || !validInputBytes(data, 304u) ||
        !positionSpan(outFrames24, 24u) || !outFlags ||
        (reinterpret_cast<uintptr_t>(outFlags) % alignof(u32)) != 0 ||
        !validInputBytes(outFlags, sizeof(u32))) {
        return 0u;
    }
    const uintptr_t inBeg = reinterpret_cast<uintptr_t>(data), inEnd = inBeg + 304u;
    const uintptr_t fBeg = reinterpret_cast<uintptr_t>(outFrames24), fEnd = fBeg + 24u * sizeof(double);
    const uintptr_t flBeg = reinterpret_cast<uintptr_t>(outFlags), flEnd = flBeg + sizeof(u32);
    if ((inBeg < fEnd && fBeg < inEnd) || (inBeg < flEnd && flBeg < inEnd) || (fBeg < flEnd && flBeg < fEnd)) {
        return 0u;
    }
    u32 hdr[4]{};
    std::memcpy(hdr, data, 16u);
    if (hdr[0] >= static_cast<u32>(editor::creation::ObjectType::Count) ||
        (hdr[1] & ~15u) != 0u || ((hdr[1] & 2u) != 0u && (hdr[1] & 1u) == 0u) || hdr[2] > 3u) {
        return 0u;
    }
    constexpr ViewKind kWebViews[]{ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front};
    editor::creation::PlacementInput in{};
    in.type = static_cast<editor::creation::ObjectType>(hdr[0]);
    in.hasParent = (hdr[1] & 1u) != 0u;
    in.parentIsCloner = (hdr[1] & 2u) != 0u;
    in.hasBoundSource = (hdr[1] & 4u) != 0u;
    in.hasDrawingPlane = (hdr[1] & 8u) != 0u;
    in.viewKind = kWebViews[hdr[2]];
    in.existingDirLights = hdr[3];
    std::memcpy(in.parentWorldMm.data(), data + 16u, 96u);
    std::memcpy(in.sourceOrPlaneOrCamMm.data(), data + 112u, 96u);
    std::memcpy(in.sourcePivotMm.data(), data + 208u, 96u);

    editor::creation::PlacementResult res{};
    if (!editor::creation::planCreationPlacement(in, res)) return 0u;
    std::memcpy(outFrames24, res.localMm.data(), 96u);
    std::memcpy(outFrames24 + 12u, res.pivotMm.data(), 96u);
    *outFlags = (res.hasExplicitPivot ? 1u : 0u) | (static_cast<u32>(res.pivotPolicy) << 1u);
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_validate_create_inputs_v1(u32 typeId, const uint32_t* rows, u32 count) {
    if (typeId >= static_cast<u32>(editor::creation::ObjectType::Count)) return kInvalidU32;
    if (count == 0u) {
        if (rows != nullptr) return kInvalidU32;
        return static_cast<u32>(editor::creation::validateCreateInputs(
            static_cast<editor::creation::ObjectType>(typeId), {}));
    }
    if (!rows || (reinterpret_cast<uintptr_t>(rows) % alignof(u32)) != 0 ||
        count > UINT32_MAX / 8u || !validInputBytes(rows, static_cast<size_t>(count) * 8u)) {
        return kInvalidU32;
    }
    std::vector<editor::creation::CreateInputRow> inputRows(count);
    for (u32 i = 0u; i < count; ++i) {
        const u32 slot = rows[static_cast<size_t>(i) * 2u];
        const u32 fl = rows[static_cast<size_t>(i) * 2u + 1u];
        if ((fl & ~3u) != 0u) return kInvalidU32;
        inputRows[i] = {slot, (fl & 1u) != 0u, (fl & 2u) != 0u};
    }
    return static_cast<u32>(editor::creation::validateCreateInputs(
        static_cast<editor::creation::ObjectType>(typeId), inputRows));
}

// Read-only StudioLobe rows for the renderer. Each row is eight Float64s.
FRAME_WASM_EXPORT const StudioLobe* frame_wasm_studio_fill_v1(uint32_t occupied) {
    const auto rows = studioFillLights(occupied);
    return rows.empty() ? nullptr : rows.data();
}

// Each seven-word row starts as [percent, kelvin, degrees] and returns
// linear RGB, raster energy and sharpness, path tracer half angle and flux.
FRAME_WASM_EXPORT uint32_t frame_wasm_light_profiles_v1(double* rows, uint32_t count) {
    if (count > UINT32_MAX / 7 / sizeof(double) || !positionSpan(rows, count * 7)) return 0;
    for (u32 i = 0; i < count; ++i, rows += 7) {
        const auto color = lightTemperature(rows[1]);
        const auto p = projectLight(rows[0] / 100., rows[2]);
        rows[0] = color.x; rows[1] = color.y; rows[2] = color.z;
        rows[3] = p.energy; rows[4] = p.sharpness; rows[5] = p.halfAngle; rows[6] = p.flux;
    }
    return 1;
}

// Four bounds followed by x,y pairs, rewritten in place. The host
// supplies backing-store coordinates after applying its CSS transform.
FRAME_WASM_EXPORT uint32_t frame_wasm_pixel_plan_v1(double* words, uint32_t count, uint32_t w, uint32_t h, uint32_t uv) {
    if (uv > 1 || count > (UINT32_MAX / sizeof(double) - 4) / 2 || !positionSpan(words, 4 + 2 * count)) return 0;
    editor::PixelPlan plan{w,h};
    for (u32 i = 0; i < count; ++i) {
        auto* point = words + 4 + 2 * i;
        u32 x, y;
        if (!plan.place(point[0], point[1], uv != 0, x, y)) return 0;
        point[0] = x;
        point[1] = y;
    }
    words[0] = plan.left;
    words[1] = plan.top;
    words[2] = plan.right;
    words[3] = plan.bottom;
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_place_spline_v1(double* words, uint32_t view, uint32_t drawing) {
    constexpr ViewKind views[]{ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front};
    if (!positionSpan(words, 24) || view >= std::size(views) || drawing > 1) return 0;
    const auto plane = drawing ? positionFrame(words) : Mat4d{};
    editor::SplinePlacement placed{};
    if (!editor::placeSpline(views[view], placed, drawing ? &plane : nullptr)) return 0;
    std::memcpy(words, placed.local.packedAffine().data(), 12 * sizeof(double));
    std::memcpy(words + 12, placed.pivot.packedAffine().data(), 12 * sizeof(double));
    return 1;
}

// Borrowed until the next synchronous call on this WASM instance.
FRAME_WASM_EXPORT const double* frame_wasm_inverse_affine_v1(
    double ax, double ay, double az, double bx, double by, double bz,
    double cx, double cy, double cz, double tx, double ty, double tz) {
    static Mat4d inverse;
    const Mat4d a{{ax, ay, az, 0, bx, by, bz, 0, cx, cy, cz, 0, tx, ty, tz, 1}};
    return editor::transform::tryInverseAffine(a, inverse) ? inverse.m : nullptr;
}

FRAME_WASM_EXPORT const double* frame_wasm_rigid_frame_v1(
    double ax, double ay, double az, double bx, double by, double bz,
    double cx, double cy, double cz, double tx, double ty, double tz) {
    static Mat4d out;
    const Mat4d a{{ax, ay, az, 0, bx, by, bz, 0, cx, cy, cz, 0, tx, ty, tz, 1}};
    out = editor::transform::rigidFrame(a);
    return out.m;
}

FRAME_WASM_EXPORT const double* frame_wasm_euler_xyz_v1(
    uint32_t mode, double a0, double a1, double a2,
    double b0, double b1, double b2, double c0, double c1, double c2) {
    static Mat4d out;
    if (mode == 0u) {
        const Mat4d a{{a0, a1, a2, 0, b0, b1, b2, 0, c0, c1, c2, 0, 0, 0, 0, 1}};
        const Vec3d e = editor::transform::extractEulerXYZ(a);
        out = Mat4d{};
        out.m[0] = e.x;
        out.m[1] = e.y;
        out.m[2] = e.z;
        return out.m;
    }
    if (mode == 1u) {
        out = editor::transform::fromEulerXYZ({a0, a1, a2});
        return out.m;
    }
    return nullptr;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_apply_stretch_v1(double* words, uint32_t uniform) {
    if (!positionSpan(words, 19) || uniform > 1u) return 0u;
    for (int i = 0; i < 15; ++i) if (!std::isfinite(words[i])) return 0u;
    if (!std::isfinite(words[18])) return 0u;
    const Mat4d m = positionFrame(words);
    const Vec3d pivot{words[12], words[13], words[14]};
    const Vec3d axis{words[15], words[16], words[17]};
    const double factor = words[18];
    if (!uniform && (!std::isfinite(axis.x) || !std::isfinite(axis.y) || !std::isfinite(axis.z) ||
                     std::max({std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)}) == 0.0)) {
        return 0u;
    }
    const Mat4d out = uniform
        ? editor::transform::applyUniformScaleAbout(m, factor, pivot)
        : editor::transform::applyStretchAbout(m, axis, factor, pivot);
    std::memcpy(words, out.packedAffine().data(), 12 * sizeof(double));
    return 1u;
}

FRAME_WASM_EXPORT double frame_wasm_roundoff_tolerance_v1(const double* values, uint32_t count) {
    if (count == 0u) return 0.0;
    if (!values || count > UINT32_MAX / sizeof(double) ||
        reinterpret_cast<uintptr_t>(values) % alignof(double) != 0u ||
        !validInputBytes(values, static_cast<size_t>(count) * sizeof(double))) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    return frame::numericRoundoffTolerance({values, count});
}

FRAME_WASM_EXPORT double frame_wasm_min_scale_size_v1(double restMaxAbs, double worldSpanMax) {
    return editor::transform::minimumScaleSize(restMaxAbs, worldSpanMax);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_coord_pose_v1(void* packet) {
    using namespace editor::transform;
    if (!packet || reinterpret_cast<uintptr_t>(packet) % alignof(CoordPoseRequest) != 0u ||
        !validInputBytes(packet, sizeof(CoordPoseRequest))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    CoordPoseRequest req{};
    std::memcpy(&req, packet, sizeof(req));
    CoordPose pose{};
    const Status st = computeCoordPose(req, pose);
    if (st == Status::Ok) std::memcpy(packet, &pose, sizeof(pose));
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_transform_delta_v1(void* packet, uint32_t mode) {
    using namespace editor::transform;
    if (!packet || mode > 1u ||
        reinterpret_cast<uintptr_t>(packet) % alignof(TransformDeltaRequest) != 0u ||
        !validInputBytes(packet, sizeof(TransformDeltaRequest))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    TransformDeltaRequest req{};
    std::memcpy(&req, packet, sizeof(req));
    WorldDelta delta{};
    Status st = Status::InvalidInput;
    if (mode == 0u) {
        if (req.channel > 2u) return static_cast<uint32_t>(Status::InvalidInput);
        st = buildNumericDelta(req.pose, req.currentSizeMm, req.spec.minScaleFloorMm,
                               static_cast<Channel>(req.channel), req.axis, req.value,
                               (req.spec.flags & kApplyEditPivot) != 0u,
                               (req.spec.flags & kApplyStrictSize) != 0u, delta);
    } else {
        st = buildTransformApplyDelta(req.pose, req.currentSizeMm, req.spec, delta);
    }
    if (st == Status::Ok) std::memcpy(packet, &delta, sizeof(delta));
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_apply_object_delta_v1(
    const void* header, editor::transform::ObjectDeltaRow* rows, uint32_t rowCount) {
    using namespace editor::transform;
    if (!header || reinterpret_cast<uintptr_t>(header) % alignof(ObjectDeltaHeader) != 0u ||
        !validInputBytes(header, sizeof(ObjectDeltaHeader))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (rowCount > 0u) {
        if (!rows || rowCount > UINT32_MAX / sizeof(ObjectDeltaRow) ||
            reinterpret_cast<uintptr_t>(rows) % alignof(ObjectDeltaRow) != 0u ||
            !validInputBytes(rows, static_cast<size_t>(rowCount) * sizeof(ObjectDeltaRow))) {
            return static_cast<uint32_t>(Status::InvalidInput);
        }
    }
    ObjectDeltaHeader hdr{};
    std::memcpy(&hdr, header, sizeof(hdr));
    return static_cast<uint32_t>(planObjectDelta({rows, rowCount}, hdr));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_live_batch_v1(
    editor::transform::LiveBatchNode* nodes, uint32_t nodeCount,
    const editor::transform::LiveBatchItem* items, uint32_t itemCount, uint32_t worldSpace) {
    using namespace editor::transform;
    setLastError("");
    if (worldSpace > 1u) {
        setLastError("Invalid coordinate space");
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (nodeCount > 0u && (!nodes || nodeCount > UINT32_MAX / sizeof(LiveBatchNode) ||
        reinterpret_cast<uintptr_t>(nodes) % alignof(LiveBatchNode) != 0u ||
        !validInputBytes(nodes, static_cast<size_t>(nodeCount) * sizeof(LiveBatchNode)))) {
        setLastError("Invalid live transform nodes");
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (itemCount > 0u && (!items || itemCount > UINT32_MAX / sizeof(LiveBatchItem) ||
        reinterpret_cast<uintptr_t>(items) % alignof(LiveBatchItem) != 0u ||
        !validInputBytes(items, static_cast<size_t>(itemCount) * sizeof(LiveBatchItem)))) {
        setLastError("Invalid live transform items");
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    const Status st = planLiveBatch({nodes, nodeCount}, {items, itemCount}, worldSpace != 0u);
    if (st == Status::SingularFrame) setLastError("Transform matrix must be invertible");
    else if (st == Status::Overflow) setLastError("Transform exceeds finite Float64 range");
    else if (st == Status::Cycle) setLastError("Transform hierarchy cycle");
    else if (st == Status::InvalidInput) setLastError("Invalid live transform item");
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_auto_pivot_v1(
    void* header, editor::transform::AutoPivotRow* roots, uint32_t rootCount) {
    using namespace editor::transform;
    if (!header || reinterpret_cast<uintptr_t>(header) % alignof(AutoPivotHeader) != 0u ||
        !validInputBytes(header, sizeof(AutoPivotHeader))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (rootCount > 0u && (!roots || rootCount > UINT32_MAX / sizeof(AutoPivotRow) ||
        reinterpret_cast<uintptr_t>(roots) % alignof(AutoPivotRow) != 0u ||
        !validInputBytes(roots, static_cast<size_t>(rootCount) * sizeof(AutoPivotRow)))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    AutoPivotHeader hdr{};
    std::memcpy(&hdr, header, sizeof(hdr));
    const Status st = planAutoPivot(hdr, {roots, rootCount});
    if (st == Status::Ok || st == Status::Unchanged) std::memcpy(header, &hdr, sizeof(hdr));
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_position_v1(double* words, uint32_t axis, double value, uint32_t objectSpace) {
    using namespace editor;
    if (!positionSpan(words, 33) || objectSpace > 1) return 0;
    auto frame = positionFrame(words);
    PositionChange change{};
    const auto result = placePosition(frame, positionFrame(words + 18), {words[30], words[31], words[32]},
                                      axis, value, objectSpace != 0, change);
    if (result == PositionResult::Changed) {
        if (!writePosition(frame, change, false)) return 0;
        static_assert(sizeof(PositionChange) == 6 * sizeof(double));
        std::memcpy(words + 12, &change, sizeof(change));
        std::memcpy(words + 9, frame.m + 12, 3 * sizeof(double));
    }
    return static_cast<uint32_t>(result);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replay_position_v1(double* words, uint32_t inverse) {
    if (!positionSpan(words, 18) || inverse > 1) return 0;
    auto frame = positionFrame(words);
    editor::PositionChange change{};
    std::memcpy(&change, words + 12, sizeof(change));
    if (!editor::writePosition(frame, change, inverse != 0)) return 0;
    std::memcpy(words + 9, frame.m + 12, 3 * sizeof(double));
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_rescale_v1(editor::RescaleRow* rows, uint32_t count, double factor) {
    using Row = editor::RescaleRow;
    static_assert(sizeof(Row) == 128 && alignof(Row) == 8);
    if (!rows || !count || count > UINT32_MAX / sizeof(Row) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(Row) ||
        !validInputBytes(rows, static_cast<size_t>(count) * sizeof(Row))) {
        return 0;
    }
    return static_cast<uint32_t>(editor::planRescale({rows, count}, factor));
}

FRAME_WASM_EXPORT double frame_wasm_numeric_step_v1(double value, double unit, double fixed,
    double minStep, int32_t prec, uint32_t flags, bool keyboard, bool shift, bool alt) {
    if (!(unit > 0) || !std::isfinite(unit) || !std::isfinite(value) || !std::isfinite(fixed) ||
        !std::isfinite(minStep) || minStep < 0) return std::numeric_limits<double>::quiet_NaN();
    const editor::NumericScrubSpec spec{.stepFixed = fixed, .minStep = minStep, .unit = unit, .prec = prec, .flags = flags};
    return editor::numericStepFor(spec, value, keyboard, shift, alt);
}

FRAME_WASM_EXPORT double frame_wasm_numeric_edit_v1(double value, double unit, double lo,
    double hi, int32_t prec, uint32_t flags, bool quantize) {
    if (!(unit > 0) || !std::isfinite(unit) || !(lo <= hi)) return std::numeric_limits<double>::quiet_NaN();
    const editor::NumericScrubSpec spec{.minVal = lo, .maxVal = hi, .unit = unit, .prec = prec, .flags = flags};
    return editor::numericEdit(spec, value, quantize);
}

FRAME_WASM_EXPORT int32_t frame_wasm_numeric_scrub_step_v2(void* ptr, double dx, double dy, double unit,
    double lo, double hi, double fixed, double minStep, int32_t prec, uint32_t flags) {
    using State = editor::NumericScrubState;
    static_assert(sizeof(State) == 48 && alignof(State) == 8);
    if (!ptr || (reinterpret_cast<uintptr_t>(ptr) % alignof(State)) != 0u ||
        !validInputBytes(ptr, sizeof(State))) {
        return -1;
    }
    State state{};
    std::memcpy(&state, ptr, sizeof(state));
    const int32_t rc = editor::advanceNumericScrub({lo, hi, fixed, minStep, unit, prec, flags}, state, dx, dy);
    if (rc >= 0) std::memcpy(ptr, &state, sizeof(state));
    return rc;
}

FRAME_WASM_EXPORT int32_t frame_wasm_field_validate_text_v1(uint32_t kind, const uint16_t* ptr, uint32_t utf16Len) {
    if (kind > 2 || utf16Len > UINT32_MAX / sizeof(uint16_t)) return 0;
    if (utf16Len > 0u) {
        if (!ptr || (reinterpret_cast<uintptr_t>(ptr) % alignof(uint16_t)) != 0u ||
            !validInputBytes(ptr, static_cast<size_t>(utf16Len) * sizeof(uint16_t))) {
            return 0;
        }
    }
    const std::span<const uint16_t> span(ptr ? ptr : nullptr, utf16Len);
    switch (kind) {
        case 0u: return editor::fields::validateNativeNameUtf16(span) ? 1 : 0;
        case 1u: return editor::fields::validateFieldIdUtf16(span) ? 1 : 0;
        case 2u: return editor::fields::validateParamStringUtf16(span) ? 1 : 0;
        default: return 0;
    }
}

// FieldFlags describe a scalar declaration, not a batch write row.
// Return FieldStatus so callers can distinguish type, range and precision.
FRAME_WASM_EXPORT uint32_t frame_wasm_field_validate_number_v1(uint32_t flags, double value,
                                                              double minimum, double maximum) {
    using namespace editor::fields;
    constexpr uint32_t allowed = kFieldHasMin | kFieldHasMax | kFieldIsInteger;
    const bool hasMin = (flags & kFieldHasMin) != 0, hasMax = (flags & kFieldHasMax) != 0;
    if ((flags & ~allowed) || !std::isfinite(minimum) || !std::isfinite(maximum) ||
        (hasMin && hasMax && minimum > maximum))
        return static_cast<uint32_t>(FieldStatus::InvalidArgument);
    return static_cast<uint32_t>(validateNumericValue(hasMin, minimum, hasMax, maximum,
                                                       (flags & kFieldIsInteger) != 0, value));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_field_write_preflight_v1(const void* rowsPtr,
                                                               uint32_t count,
                                                               uint32_t* outFailedIndex) {
    using Row = editor::fields::FieldWriteCheckRow;
    static_assert(sizeof(Row) == 32u && alignof(Row) == 8u);
    if (outFailedIndex && ((reinterpret_cast<uintptr_t>(outFailedIndex) % alignof(uint32_t)) != 0u ||
                           !validInputBytes(outFailedIndex, sizeof(uint32_t)))) {
        return static_cast<uint32_t>(editor::fields::FieldStatus::InvalidArgument);
    }
    if (count == 0u || count > UINT32_MAX / sizeof(Row)) {
        if (outFailedIndex) *outFailedIndex = 0u;
        return static_cast<uint32_t>(editor::fields::FieldStatus::BatchLimitExceeded);
    }
    if (!rowsPtr || (reinterpret_cast<uintptr_t>(rowsPtr) % alignof(Row)) != 0u ||
        !validInputBytes(rowsPtr, static_cast<size_t>(count) * sizeof(Row))) {
        if (outFailedIndex) *outFailedIndex = 0u;
        return static_cast<uint32_t>(editor::fields::FieldStatus::InvalidArgument);
    }
    const auto* rows = reinterpret_cast<const Row*>(rowsPtr);
    uint32_t failedIdx = 0u;
    const auto status = editor::fields::validateWriteBatch({rows, count}, failedIdx);
    if (outFailedIndex) *outFailedIndex = failedIdx;
    return static_cast<uint32_t>(status);
}

FRAME_WASM_EXPORT const uint32_t* frame_wasm_field_native_options_v2() {
    using namespace editor::fields;
    static_assert(sizeof(NativeFieldOption) == 16 && offsetof(NativeParamSpec, flags) == 18 &&
                  offsetof(NativeParamSpec, minVal) == 24 && offsetof(NativeParamSpec, maxVal) == 32);
    static_assert(kFieldHasMin == 1 && kFieldHasMax == 2 && kFieldIsInteger == 4 && kFieldReadWrite == 16);
    const auto rows = nativeFieldOptions();
    static const uint32_t view[]{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(rows.data())),
                                 static_cast<uint32_t>(rows.size())};
    return view;
}

// Only presence facts cross this boundary. No owner strings or document
// addresses are retained. Each result points to a constant UTF-8 literal.
FRAME_WASM_EXPORT const char* frame_wasm_author_reference_status_v1(uint32_t bits) {
    if (bits >= 128u || (bits & 12u) == 12u || (bits & 96u) == 96u) return nullptr;
    const auto owners = bits & 4u ? 0u : bits & 8u ? 2u : 1u;
    const auto kind = bits & 32u ? "record" : bits & 64u ? "field" : "object";
    return editor::author::classifyReferenceStatus(bits & 1u, bits & 2u, owners, kind, bits & 16u);
}

FRAME_WASM_EXPORT int32_t frame_wasm_author_validate_v1(uint32_t mode, const uint8_t* fvPtr, uint32_t fvLen) {
    setLastError("");
    if (fvLen > 0u && (!fvPtr || !validInputBytes(fvPtr, fvLen))) {
        setLastError("Invalid author data buffer");
        return 0;
    }
    hash::FrameValue fv{};
    std::string err;
    if (!hash::decodeFrameValue({fvPtr, fvLen}, fv, &err)) {
        setLastError(err.empty() ? "Invalid author data encoding" : err);
        return 0;
    }
    bool ok = false;
    switch (mode) {
    case 0u: ok = editor::author::validateAuthorJsonValue(fv, err); break;
    case 1u: ok = editor::author::validateAuthorReference(fv, err); break;
    case 2u: ok = editor::author::validateAuthorRecord(fv, err); break;
    case 3u: ok = editor::author::validateAuthorEnvelope(fv, err); break;
    default: err = "Unsupported author validation mode"; break;
    }
    if (!ok) {
        setLastError(err.empty() ? "Invalid author data" : err);
        return 0;
    }
    return 1;
}

FRAME_WASM_EXPORT const char* frame_wasm_doc_status_v1(uint32_t valid, uint32_t owners) {
    return valid <= 1 ? doc::referenceStatus(valid != 0, owners) : nullptr;
}

// One call per read or edit. Retain neither text nor scene IDs on this side.
// References are offsets into the original string, including unpaired UTF-16 units.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_v1(uint32_t op, const uint16_t* data, uint32_t length,
        uint32_t argLength, uint32_t start, uint32_t end, uint32_t inserted) {
    setLastError("");
    if (op > 3 || !data || (reinterpret_cast<uintptr_t>(data) & 1u) ||
        static_cast<u64>(length) + argLength > UINT32_MAX / sizeof(u16) ||
        !validInputBytes(data, (length + argLength) * sizeof(u16))) {
        setLastError("Invalid documentation input");
        return 0;
    }
    const doc::Text text(data, length), arg(data + length, argLength);
    std::vector<u8> out;
    const auto word = [&](u32 value) {
        const size_t at = out.size();
        out.resize(at + sizeof(value));
        std::memcpy(out.data() + at, &value, sizeof(value));
    };
    if (op == 0) {
        word(static_cast<u32>(doc::replacement(text, start, end, arg, inserted)));
    } else if (op == 1) {
        if (arg.empty()) {
            setLastError("Nonempty literal search required");
            return 0;
        }
        const auto matches = doc::search(text, arg);
        if (matches.size() >= UINT32_MAX / sizeof(u32)) {
            setLastError("Search results exceed the WASM address space");
            return 0;
        }
        word(0); // No truncation.
        for (const u32 offset : matches) word(offset);
    } else if (op == 2) {
        for (const auto& ref : doc::references(text)) {
            word(static_cast<u32>(ref.line));
            word(static_cast<u32>(ref.start));
            word(static_cast<u32>(ref.end));
            word(ref.id.has_value());
        }
    } else {
        const auto policy = doc::admission(start, length);
        if (policy == doc::Append::Reject) {
            setLastError("Invalid documentation text");
            return 0;
        }
        const auto prefix = policy == doc::Append::Join ? doc::divider : std::string_view{};
        word(static_cast<u32>(prefix.size()));
        for (const char c : prefix) word(static_cast<u8>(c));
        for (const auto& ref : doc::references(text)) if (ref.id) word(static_cast<u32>(ref.start));
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_author_transform_v1(uint32_t mode, const uint8_t* fvPtr, uint32_t fvLen) {
    setLastError("");
    auto packFv = [](const hash::FrameValue& v) -> uint32_t {
        std::vector<uint8_t> out;
        if (!hash::encodeFrameValue(v, out)) {
            setLastError("Failed to encode author transform result");
            return 0u;
        }
        return storeBytesResult(std::move(out));
    };
    auto failObj = [&](const std::string& msg, const char* code = nullptr) -> uint32_t {
        hash::FrameValue res{};
        res.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue okV{}; okV.kind = hash::FrameValue::Kind::Bool; okV.boolVal = false;
        hash::FrameValue erV{}; erV.kind = hash::FrameValue::Kind::String; erV.strVal = msg;
        res.objectVal.emplace_back("ok", std::move(okV));
        res.objectVal.emplace_back("error", std::move(erV));
        if (code) {
            hash::FrameValue c{}; c.kind = hash::FrameValue::Kind::String; c.strVal = code;
            res.objectVal.emplace_back("code", std::move(c));
        }
        return packFv(res);
    };
    auto okObj = [&](bool hasVal, hash::FrameValue val) -> uint32_t {
        hash::FrameValue res{};
        res.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue okV{}; okV.kind = hash::FrameValue::Kind::Bool; okV.boolVal = true;
        hash::FrameValue hvV{}; hvV.kind = hash::FrameValue::Kind::Bool; hvV.boolVal = hasVal;
        res.objectVal.emplace_back("ok", std::move(okV));
        res.objectVal.emplace_back("hasValue", std::move(hvV));
        if (hasVal) res.objectVal.emplace_back("value", std::move(val));
        return packFv(res);
    };
    auto readMapPairs = [](const hash::FrameValue* arr) -> editor::author::StringMap {
        editor::author::StringMap m;
        if (!arr || arr->kind != hash::FrameValue::Kind::Array) return m;
        m.reserve(arr->arrayVal.size());
        for (const auto& pair : arr->arrayVal) {
            if (pair.kind == hash::FrameValue::Kind::Array && pair.arrayVal.size() == 2u &&
                pair.arrayVal[0].kind == hash::FrameValue::Kind::String &&
                pair.arrayVal[1].kind == hash::FrameValue::Kind::String) {
                m.emplace_back(pair.arrayVal[0].strVal, pair.arrayVal[1].strVal);
            }
        }
        editor::author::sortStringMap(m);
        return m;
    };

    if (fvLen == 0u || fvLen > 32u * 1024u * 1024u || !fvPtr || !validInputBytes(fvPtr, fvLen)) {
        return failObj("Invalid author transform buffer");
    }
    hash::FrameValue req{};
    std::string err;
    if (!hash::decodeFrameValue({fvPtr, fvLen}, req, &err) || req.kind != hash::FrameValue::Kind::Object) {
        return failObj(err.empty() ? "Invalid author transform request" : err);
    }

    if (mode == 0u) {
        auto* inp = req.findKeyMut("input");
        if (!inp || inp->kind == hash::FrameValue::Kind::Null || inp->kind == hash::FrameValue::Kind::Undefined) {
            return okObj(false, {});
        }
        const auto ownerMap = readMapPairs(req.findKey("ownerMap"));
        const auto rootMap = readMapPairs(req.findKey("rootMap"));
        const auto* hasRoot = req.findKey("hasRootMap");
        const bool hasRootMap = (hasRoot && hasRoot->kind == hash::FrameValue::Kind::Bool && hasRoot->boolVal);
        const auto status = editor::author::remapAuthorEnvelope(*inp, ownerMap, rootMap, hasRootMap, err);
        if (status != editor::author::AuthorStatus::Ok) return failObj(err, editor::author::statusErrorCode(status));
        return okObj(true, std::move(*inp));
    }
    if (mode == 1u) {
        const auto ownerMap = readMapPairs(req.findKey("ownerMap"));
        const auto rootMap = readMapPairs(req.findKey("rootMap"));
        bool hasOut = false;
        hash::FrameValue out{};
        const auto status = editor::author::mergeAuthorEnvelopes(req.findKeyMut("current"), req.findKeyMut("incoming"),
                                                                 ownerMap, rootMap, hasOut, out, err);
        if (status != editor::author::AuthorStatus::Ok) return failObj(err, editor::author::statusErrorCode(status));
        return okObj(hasOut, std::move(out));
    }
    if (mode == 2u) {
        const auto* root = req.findKey("root");
        const auto* objs = req.findKey("objectEnvelopes");
        if (!root || root->kind == hash::FrameValue::Kind::Null || root->kind == hash::FrameValue::Kind::Undefined) {
            return okObj(false, {});
        }
        std::span<const hash::FrameValue> envSpan{};
        if (objs && objs->kind == hash::FrameValue::Kind::Array) envSpan = objs->arrayVal;
        bool hasOut = false;
        hash::FrameValue out{};
        if (!editor::author::computeAuthorClosure(*root, envSpan, hasOut, out, err)) {
            return failObj(err);
        }
        return okObj(hasOut, std::move(out));
    }
    return failObj("Unsupported author transform mode");
}

FRAME_WASM_EXPORT uint32_t frame_wasm_author_plan_replace_v1(const uint8_t* fvPtr, uint32_t fvLen) {
    setLastError("");
    auto packResult = [](editor::author::AuthorReplacePlan&& plan) -> uint32_t {
        hash::FrameValue res{};
        res.kind = hash::FrameValue::Kind::Object;
        res.objectVal.reserve(plan.changed ? 6u : 4u);
        hash::FrameValue stV{}; stV.kind = hash::FrameValue::Kind::Int; stV.intVal = static_cast<i64>(plan.status);
        hash::FrameValue cdV{}; cdV.kind = hash::FrameValue::Kind::String;
        const char* code = editor::author::statusErrorCode(plan.status);
        cdV.strVal = code ? code : "";
        hash::FrameValue erV{}; erV.kind = hash::FrameValue::Kind::String; erV.strVal = std::move(plan.error);
        hash::FrameValue chV{}; chV.kind = hash::FrameValue::Kind::Bool; chV.boolVal = plan.changed;
        res.objectVal.emplace_back("status", std::move(stV));
        res.objectVal.emplace_back("code", std::move(cdV));
        res.objectVal.emplace_back("error", std::move(erV));
        res.objectVal.emplace_back("changed", std::move(chV));
        if (plan.changed) {
            res.objectVal.emplace_back("next", std::move(plan.nextEnvelope));
        }
        std::vector<uint8_t> out;
        if (!hash::encodeFrameValue(res, out)) {
            setLastError("Failed to encode author replace plan");
            return 0u;
        }
        return storeBytesResult(std::move(out));
    };
    editor::author::AuthorReplacePlan failPlan{};
    failPlan.status = editor::author::AuthorStatus::InvalidArgument;
    if (fvLen == 0u || fvLen > 32u * 1024u * 1024u || !fvPtr || !validInputBytes(fvPtr, fvLen)) {
        failPlan.error = "Invalid author replace buffer";
        return packResult(std::move(failPlan));
    }
    hash::FrameValue req{};
    if (!hash::decodeFrameValue({fvPtr, fvLen}, req, &failPlan.error) || req.kind != hash::FrameValue::Kind::Object) {
        if (failPlan.error.empty()) failPlan.error = "Invalid author replace request";
        return packResult(std::move(failPlan));
    }
    const auto* prev = req.findKey("previous");
    auto* alloc = req.findKeyMut("allocated");
    const auto* curEp = req.findKey("currentEpoch");
    const auto* expEp = req.findKey("expectedEpoch");
    const auto* expRv = req.findKey("expectedRevision");
    auto* recs = req.findKeyMut("records");
    if (!prev || !curEp || curEp->kind != hash::FrameValue::Kind::String ||
        !expEp || expEp->kind != hash::FrameValue::Kind::String || !expRv || !recs) {
        failPlan.error = "Invalid author replace request shape";
        return packResult(std::move(failPlan));
    }
    std::vector<std::string> allocatedIds;
    if (alloc && alloc->kind == hash::FrameValue::Kind::Array) {
        allocatedIds.reserve(alloc->arrayVal.size());
        for (auto& item : alloc->arrayVal) {
            if (item.kind == hash::FrameValue::Kind::String) allocatedIds.push_back(std::move(item.strVal));
        }
    }
    u64 expectedRev = 0u;
    bool validExpRev = false;
    if (expRv->kind == hash::FrameValue::Kind::Int) {
        if (expRv->intVal >= 0 && expRv->intVal < editor::author::kMaxSafeInt) {
            expectedRev = static_cast<u64>(expRv->intVal);
            validExpRev = true;
        }
    } else if (expRv->kind == hash::FrameValue::Kind::Double) {
        const f64 d = expRv->dblVal;
        if (std::isfinite(d) && std::trunc(d) == d && d >= 0.0 && d < 9007199254740991.0) {
            expectedRev = static_cast<u64>(d);
            validExpRev = true;
        }
    }
    if (!validExpRev) {
        failPlan.error = "expected requires integer revision";
        return packResult(std::move(failPlan));
    }
    return packResult(editor::author::planAuthorReplace(
        *prev, allocatedIds, curEp->strVal, expEp->strVal, expectedRev, std::move(*recs)));
}

// One span per occurrence, with offsets into a shared Float32 point table.
// Replace the first row with the result only after reading every span.
FRAME_WASM_EXPORT u32 frame_wasm_measure_points_v1(void* data, u32 count, u32 points) {
    struct Span { Mat4d frame; u32 first, size; };
    static_assert(sizeof(Span) == 136 && sizeof(Vec3f) == 12 && sizeof(editor::PointBounds) == 48);
    const u64 bytes = u64(count) * sizeof(Span) + u64(points) * sizeof(Vec3f);
    if (!data || !count || !points || bytes > UINT32_MAX || uintptr_t(data) % alignof(Span) ||
        !validInputBytes(data, size_t(bytes))) return 0;
    const auto* rows = static_cast<const Span*>(data);
    const auto* xyz = reinterpret_cast<const Vec3f*>(rows + count);
    editor::PointBounds result;
    for (u32 i = 0; i < count; ++i) {
        const auto& row = rows[i];
        if (row.first > points || row.size > points - row.first) return 0;
        result.addPoints(row.frame, {xyz + row.first, row.size});
    }
    if (result.empty()) return 0;
    std::memcpy(data, &result, sizeof(result));
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_inspect_groups_v1(editor::InspectionRow* rows, uint32_t count) {
    using Row = editor::InspectionRow;
    static_assert(sizeof(Row) == 72 && offsetof(Row, min) == 24 && offsetof(Row, max) == 48);
    if (!rows || !count || count > UINT32_MAX / sizeof(Row) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(Row) ||
        !validInputBytes(rows, count * sizeof(Row))) return 0;
    return editor::inspectGroups({rows, count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_change_parent_v1(editor::ParentFrame* rows, uint32_t from, uint32_t to) {
    using namespace frame::editor;
    static_assert(sizeof(ParentFrame) == 104 && sizeof(ParentChange) == 104);
    constexpr auto maxCount = (UINT32_MAX - sizeof(ParentChange)) / sizeof(ParentFrame);
    if (!rows || !from || from > maxCount || to > maxCount - from ||
        reinterpret_cast<uintptr_t>(rows) % alignof(ParentFrame) ||
        !validInputBytes(rows, (from + to) * sizeof(ParentFrame) + sizeof(ParentChange))) return 0;
    auto* out = reinterpret_cast<ParentChange*>(rows + from + to);
    return static_cast<uint32_t>(changeParent({rows, from}, {rows + from, to}, *out));
}

// Immutable 240-byte edits followed by 112-byte publication slots. A slot
// supplies the live parent GUID and receives the chosen link and mm frame.
// Host publishes only after the entire span succeeds. No retained pointers.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_parents_v1(void* memory, uint32_t count, uint32_t inverse) {
    struct Record {
        Guid128 owner, before, after;
        editor::PackedFrame oldLocal, newLocal;
    };
    struct Slot { Guid128 parent; editor::PackedFrame local; };
    static_assert(sizeof(Record) == 240 && sizeof(Slot) == 112);
    constexpr auto stride = sizeof(Record) + sizeof(Slot);
    if (!memory || !count || inverse > 1 || count > UINT32_MAX / stride ||
        reinterpret_cast<uintptr_t>(memory) % alignof(Record) ||
        !validInputBytes(memory, count * stride)) return 0;
    const auto* edits = static_cast<Record*>(memory);
    auto* slots = reinterpret_cast<Slot*>(static_cast<Record*>(memory) + count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& e = edits[i];
        const editor::ParentEdit edit{e.owner, {e.before, SceneFrame::fromMm(e.oldLocal)},
                                               {e.after, SceneFrame::fromMm(e.newLocal)}};
        editor::ParentState state{slots[i].parent, {}};
        if (!editor::writeParent(state, edit, inverse != 0)) return 0;
        slots[i] = {state.parent, state.local.packedMm()};
    }
    return 1;
}

// Place the saved ascending slots at the front of the output buffer.
// Check the whole packet before overwriting even one source position.
FRAME_WASM_EXPORT uint32_t frame_wasm_restore_slots_v1(size_t* rows, uint32_t saved, uint32_t total) {
    static_assert(sizeof(size_t) == 4);
    if (!rows || !saved || saved > total || total > UINT32_MAX / sizeof(size_t) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(size_t) || !validInputBytes(rows, total * sizeof(size_t)))
        return 0;
    for (uint32_t i = 1; i < saved; ++i) if (rows[i] <= rows[i - 1]) return 0;
    const auto first = editor::restoreSlots(total - saved, saved, {rows, saved},
        [&](size_t out, size_t source) { rows[out] = source; });
    for (size_t i = 0; i < first; ++i) rows[i] = i;
    return 1;
}

// One (source, neighbor, scratch) triplet followed by one inverse pair
// per affected row. No full document, retained pointer or nested browser call.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_row_order_v1(editor::RowWrite* writes, uint32_t count, uint32_t capacity) {
    static_assert(sizeof(editor::RowWrite) == 12 && sizeof(editor::RowPlacement) == 8);
    constexpr auto stride = sizeof(editor::RowWrite) + sizeof(editor::RowPlacement);
    if (!writes || !count || count > capacity || count > UINT32_MAX / stride ||
        reinterpret_cast<uintptr_t>(writes) % alignof(editor::RowWrite) ||
        !validInputBytes(writes, count * stride)) return 0;
    auto* inverse = reinterpret_cast<editor::RowPlacement*>(writes + count);
    return editor::writeRowOrder({writes, count}, {inverse, count}, capacity);
}

// Rows are caller-owned scratch. Reject the whole graph before any edit.
FRAME_WASM_EXPORT uint32_t frame_wasm_freeze_targets_v1(editor::TargetFreeze* rows, uint32_t count) {
    static_assert(sizeof(editor::TargetFreeze) == 39 * sizeof(double));
    if (!rows || !count || count > UINT32_MAX / sizeof(*rows) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::TargetFreeze) ||
        !validInputBytes(rows, count * sizeof(*rows))) return 0;
    for (uint32_t i = 0; i < count; ++i)
        if (!editor::freezeTargetLocal(rows[i])) return 0;
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_write_instance_v1(editor::InstanceBinding* edit, uint32_t inverse) {
    static_assert(sizeof(editor::InstanceBinding) == 48 && sizeof(Guid128) == 16);
    if (!edit || inverse > 1 || reinterpret_cast<uintptr_t>(edit) % alignof(editor::InstanceBinding) ||
        !validInputBytes(edit, 64)) return 0;
    auto* live = reinterpret_cast<Guid128*>(edit + 1);
    const auto* target = editor::instanceTarget(*edit, *live, inverse != 0);
    if (!target) return 0;
    *live = *target;
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_links_v1(editor::ReplicaRow* rows, uint32_t count) {
    static_assert(sizeof(editor::ReplicaRow) == 24);
    if (!rows || !count || count > UINT32_MAX / sizeof(*rows) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::ReplicaRow) ||
        !validInputBytes(rows, count * sizeof(*rows))) return 0;
    return editor::validReplicaLinks({rows, count});
}

static bool validTargetRows(editor::TargetRow* rows, uint32_t count) {
    static_assert(sizeof(editor::TargetRow) == 16);
    return rows && count && count <= UINT32_MAX / sizeof(*rows) &&
           reinterpret_cast<uintptr_t>(rows) % alignof(editor::TargetRow) == 0 &&
           validInputBytes(rows, count * sizeof(*rows));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_camera_transfer_v1(uint32_t state, uint32_t flags) {
    editor::CameraTransfer cameras{(state & 1u) != 0};
    const auto accepted = cameras.admit(static_cast<u8>(flags), 2u);
    return (accepted & 2u) | static_cast<uint32_t>(cameras.occupied);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_channel_reference_v1(const char* path, uint32_t bytes) {
    if (!path || !bytes || !validInputBytes(path, bytes)) return 0;
    return static_cast<uint32_t>(editor::channelReference({path, bytes}).size());
}

FRAME_WASM_EXPORT uint32_t frame_wasm_target_links_v1(editor::TargetRow* rows, uint32_t count) {
    return validTargetRows(rows, count) && editor::validTargetLinks({rows, count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_target_order_v2(editor::TargetRow* rows, uint32_t count, uint32_t camera) {
    if (!validTargetRows(rows, count)) return editor::TargetRow::none;
    return editor::targetOrder({rows, count}, camera);
}

// Bit 5 selects a Target at creation. Group history never stores it.
static_assert(sizeof(editor::defaultGroupName) - 1 <= 8 && sizeof(editor::defaultTargetName) - 1 <= 8);
// Each row has two header words, optional local and pivot frames, then
// UTF-8 bytes padded to eight bytes. Scratch belongs to the caller. No
// partially translated batch is published on failure.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_owner_payload_v1(uint8_t* data, uint32_t bytes,
                                                             uint32_t count, uint32_t mode) {
    if (!data || !count || count > bytes / 8 || bytes % 8 || reinterpret_cast<uintptr_t>(data) % 8 ||
        mode > 2 || !validInputBytes(data, bytes)) return 0;
    using Frame = editor::PackedFrame;
    static_assert(sizeof(Frame) == 96);
    for (uint32_t i = 0; i < count; ++i) {
        if (bytes < 8) return 0;
        auto* header = reinterpret_cast<uint32_t*>(data);
        const uint32_t flags = header[0], length = header[1];
        const bool omitted = (flags & 16) != 0;
        if (flags > 63 || (omitted && (mode || length))) return 0;
        const uint32_t offset = 8 + ((flags & 4) ? 96 : 0) + ((flags & 8) ? 96 : 0);
        const uint64_t end = offset + (omitted ? 8ull : ((uint64_t(length) + 7) & ~7ull));
        if (end > bytes) return 0;
        editor::OwnerPayload input{}, output{};
        input.isTarget = (flags & 32) != 0;
        auto* text = reinterpret_cast<char*>(data + offset);
        if (!omitted) input.name = std::string_view(text, length);
        input.visible = (flags & 1) != 0;
        input.enabled = (flags & 2) != 0;
        input.hasLocal = (flags & 4) != 0;
        input.hasPivot = (flags & 8) != 0;
        const auto read = [&](uint32_t at) {
            Frame frame;
            std::memcpy(frame.data(), data + at, sizeof(Frame));
            return SceneFrame::fromMm(frame);
        };
        if (input.hasLocal) input.local = read(8);
        if (input.hasPivot) input.pivot = read(offset - 96);
        if (!editor::writeOwnerPayload(output, input, static_cast<editor::OwnerTransfer>(mode))) return 0;
        if (output.name.size() > end - offset || output.hasLocal != input.hasLocal ||
            output.hasPivot != input.hasPivot) return 0;
        header[0] = (output.visible ? 1u : 0u) | (output.enabled ? 2u : 0u) |
                    (output.hasLocal ? 4u : 0u) | (output.hasPivot ? 8u : 0u);
        header[1] = static_cast<uint32_t>(output.name.size());
        if (output.hasLocal) std::memcpy(data + 8, output.local.packedMm().data(), 96);
        if (output.hasPivot) std::memcpy(data + offset - 96, output.pivot.packedMm().data(), 96);
        if (output.name.data() != text) std::memcpy(text, output.name.data(), output.name.size());
        data += static_cast<uint32_t>(end);
        bytes -= static_cast<uint32_t>(end);
    }
    return bytes == 0;
}

// Immutable (owner, parent) GUID pairs and one projected link per row.
// The caller discards all scratch if any entry fails the lifetime check.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_owner_links_v1(editor::OwnerLink* rows, uint32_t count, uint32_t insert) {
    struct Slot { Guid128 parent; uint32_t present, parentPresent; };
    static_assert(sizeof(editor::OwnerLink) == 32 && sizeof(Slot) == 24);
    constexpr auto stride = sizeof(editor::OwnerLink) + sizeof(Slot);
    if (!rows || !count || insert > 1 || count > UINT32_MAX / stride ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::OwnerLink) ||
        !validInputBytes(rows, count * stride)) return 0;
    auto* slots = reinterpret_cast<Slot*>(rows + count);
    for (uint32_t i = 0; i < count; ++i) {
        auto& slot = slots[i];
        if (slot.present > 1 || slot.parentPresent > 1) return 0;
        std::optional<Guid128> live;
        if (slot.present) live = slot.parent;
        if (!editor::writeOwnerLink(live, rows[i], slot.parentPresent != 0, insert != 0)) return 0;
        slot.parent = live.value_or(Guid128{});
        slot.present = live.has_value();
    }
    return 1;
}

// Binary journal = primary GUID then ordered GUIDs. The following scratch
// slots refer only to the projection for this step. Zero rejects, UINT32_MAX
// clears the selection, otherwise the result is a one-based primary slot.
FRAME_WASM_EXPORT uint32_t frame_wasm_write_selection_v1(Guid128* record, uint32_t count, uint32_t capacity) {
    constexpr uint32_t header = sizeof(Guid128), stride = sizeof(Guid128) + sizeof(uint32_t);
    if (!record || count > capacity || capacity == UINT32_MAX || reinterpret_cast<uintptr_t>(record) % alignof(Guid128) ||
        count > (UINT32_MAX - header) / stride || !validInputBytes(record, header + count * stride)) return 0;
    auto* slots = reinterpret_cast<uint32_t*>(record + count + 1);
    uint32_t primary;
    if (!editor::writeSelection({{record + 1, count}, *record}, std::span(slots, count), primary, kInvalidU32,
                                [&](Guid128, u32 i) { return slots[i] < capacity ? slots[i] : kInvalidU32; })) return 0;
    return count ? primary + 1 : UINT32_MAX;
}

// Float32 positions, Uint32 triangle indices and optional patch edge pairs.
// The response contains six counts, two Float64 measurements, then the
// boundary, non-manifold, crease and degenerate lists in encounter order.
FRAME_WASM_EXPORT u32 frame_wasm_mesh_topology_v1(const Vec3f* points, u32 vertices, u32 corners,
                                                  u32 hardWords, f64 angle, u32 patch) {
    static_assert(sizeof(Vec3f) == 12 && sizeof(geometry::Topology::Crease) == 24);
    const u64 words = u64{vertices} * 3 + corners + hardWords;
    if (!points || reinterpret_cast<uintptr_t>(points) % alignof(u32) || corners % 3 || hardWords % 2 ||
        patch > 1 || (!patch && hardWords) || !(angle >= 0 && angle <= 180) ||
        words > UINT32_MAX / 4 || !validInputBytes(points, words * 4)) return 0;
    const auto* ids = reinterpret_cast<const u32*>(points + vertices);
    for (u32 i = 0; i < corners + hardWords; ++i) if (ids[i] >= vertices) return 0;
    std::optional<std::span<const u32>> hard;
    if (patch) hard.emplace(ids + corners, hardWords);
    const auto t = geometry::inspectTopology({points, vertices}, {ids, corners}, angle, hard, true);
    const u32 counts[] = {t.uniqueVertices, t.edges, t.orientationWarnings, static_cast<u32>(t.boundary.size()),
                          static_cast<u32>(t.nonmanifold.size()), static_cast<u32>(t.creases.size())};
    const f64 measures[] = {t.maxAngle, t.signedVolume};
    const u64 size = sizeof(counts) + sizeof(measures) + u64{8} * (t.boundary.size() + t.nonmanifold.size())
                   + u64{24} * t.creases.size() + u64{4} * t.degenerate.size();
    if (size > UINT32_MAX) return 0;
    std::vector<u8> out;
    out.reserve(static_cast<size_t>(size));
    auto append = [&](const auto& list) {
        const auto bytes = std::as_bytes(std::span{list});
        if (bytes.empty()) return;
        const auto* ptr = reinterpret_cast<const u8*>(bytes.data());
        out.insert(out.end(), ptr, ptr + bytes.size());
    };
    append(counts); append(measures);
    append(t.boundary); append(t.nonmanifold); append(t.creases); append(t.degenerate);
    return storeBytesResult(std::move(out));
}

// The first roots rows are direct children. Remaining rows are referenced
// owners and group members. Return ordered occurrence paths, never cages.
FRAME_WASM_EXPORT u32 frame_wasm_profile_paths_v1(const u32* data, u32 count, u32 edges, u32 roots, u32 patch) {
    using Node = editor::ProfileNode;
    const u64 words = u64{count} * 3 + edges;
    if (!data || reinterpret_cast<uintptr_t>(data) % alignof(u32) || roots > count || patch > 1 ||
        words > UINT32_MAX / sizeof(u32) || !validInputBytes(data, words * sizeof(u32))) return 0;
    const std::span<const u32> members{data + count * 3, edges};
    for (auto slot : members) if (slot >= count) return 0;
    for (u32 i = 0; i < count; ++i) {
        const auto* p = data + i * 3;
        if (p[0] > Node::Group || (p[0] == Node::Instance && p[1] >= count) ||
            (p[0] == Node::Group && (p[1] > edges || p[2] > edges - p[1]))) return 0;
    }
    auto read = [&](u32 i) -> Node {
        const auto* p = data + i * 3;
        const auto kind = static_cast<Node::Kind>(p[0]);
        if (kind == Node::Instance) return {kind, p[1]};
        if (kind == Node::Group) return {kind, kInvalidU32, members.subspan(p[1], p[2])};
        return {kind};
    };
    std::vector<u8> bytes;
    auto append = [&](u32 value) {
        const auto offset = bytes.size();
        bytes.resize(offset + sizeof(value));
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    for (u32 i = 0; i < roots; ++i) {
        if (!editor::visitProfiles(i, patch != 0, read, [&](std::span<const u32> path) {
            for (u32 slot : path) if (data[slot * 3] == Node::Instance) append(slot);
            append(path.back());
        })) {
            setLastError("Instance/generator dependency cycle");
            return 0;
        }
    }
    return storeBytesResult(std::move(bytes));
}

FRAME_WASM_EXPORT u32 frame_wasm_selection_roots_v1(u32* parents, u32 count, u32 selected) {
    if (!selected) return 0;
    const u64 bytes = u64(count) * 5 + u64(selected) * 4;
    if (!parents || selected > count || bytes > UINT32_MAX || reinterpret_cast<uintptr_t>(parents) % alignof(u32) ||
        !validInputBytes(parents, u32(bytes))) return kInvalidU32;
    std::span<u32> ids(parents + count, selected);
    std::span<u8> marks(reinterpret_cast<u8*>(ids.data() + selected), count);
    for (u32 i = 0; i < count; ++i) {
        if (parents[i] != kInvalidU32 && parents[i] >= count) return kInvalidU32;
        if (i < selected) ids[i] = i;
        marks[i] = 0;
    }
    return u32(editor::compactRoots(ids, marks, [](u32 i) { return i; }, [&](u32 i) { return parents[i]; }));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_browser_rows_v1(editor::BrowserNode* nodes, uint32_t count) {
    static_assert(sizeof(editor::BrowserNode) == 20 && sizeof(editor::BrowserRow) == 12);
    constexpr uint32_t stride = sizeof(editor::BrowserNode) + sizeof(editor::BrowserRow);
    if (!count) return 0;
    if (!nodes || count > UINT32_MAX / stride || reinterpret_cast<uintptr_t>(nodes) % alignof(editor::BrowserNode) ||
        !validInputBytes(nodes, count * stride)) return UINT32_MAX;
    return editor::projectBrowser({nodes, count}, {reinterpret_cast<editor::BrowserRow*>(nodes + count), count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_stock_layout_v1(editor::BrowserNode* nodes, u32 count, u32 roots) {
    static_assert(sizeof(editor::BrowserNode) == 20 && sizeof(editor::StockRow) == 24 && sizeof(editor::BrowserRow) == 12);
    const u32 size = roots == kInvalidU32 ? 0 : roots;
    const u64 bytes = u64(count) * 56 + u64(size) * 4;
    if (!bytes) return 0;
    if (!nodes || bytes > UINT32_MAX || reinterpret_cast<uintptr_t>(nodes) % alignof(u32) ||
        !validInputBytes(nodes, static_cast<u32>(bytes))) return kInvalidU32;
    auto* stock = reinterpret_cast<editor::StockRow*>(nodes + count);
    auto* out = reinterpret_cast<editor::BrowserRow*>(stock + count);
    return editor::projectStock({nodes, count}, {stock, count}, {out, count},
        {reinterpret_cast<u32*>(out + count), size}, roots == kInvalidU32);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_parts_v1(clearance::PartRow* rows, u32 count) {
    static_assert(sizeof(clearance::PartRow) == 16);
    return count && rows && count <= UINT32_MAX / sizeof(*rows) &&
        !(reinterpret_cast<uintptr_t>(rows) % alignof(u32)) && validInputBytes(rows, count * sizeof(*rows)) &&
        clearance::groupParts({rows, count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_solo_v1(u32 action, const uint8_t* data, u32 count) {
    auto unpackGuids = [&](std::vector<Guid128>& out) -> bool {
        if (count == 0u) return data == nullptr;
        if (!data || count > UINT32_MAX / 16u || !validInputBytes(data, static_cast<size_t>(count) * 16u)) {
            return false;
        }
        out.resize(count);
        for (u32 i = 0; i < count; ++i) {
            out[i] = Guid128::fromWireBytes(data + static_cast<size_t>(i) * 16u);
        }
        return true;
    };
    switch (action) {
    case 0u: // Status
        return (count == 0u && data == nullptr) ? (documentSolo.active() ? 1u : 0u) : kInvalidU32;
    case 1u: { // Enable
        std::vector<Guid128> guids;
        if (!unpackGuids(guids)) return kInvalidU32;
        return static_cast<u32>(documentSolo.set(true, guids));
    }
    case 2u: // Disable
        return (count == 0u && data == nullptr) ? static_cast<u32>(documentSolo.set(false, {})) : kInvalidU32;
    case 3u: { // Toggle
        std::vector<Guid128> guids;
        if (!unpackGuids(guids)) return kInvalidU32;
        return documentSolo.toggle(guids) ? 1u : 0u;
    }
    case 4u: { // Prune against live GUIDs (C-26)
        std::vector<Guid128> live;
        if (!unpackGuids(live)) return kInvalidU32;
        auto guidLess = [](const Guid128& a, const Guid128& b) noexcept {
            return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo);
        };
        std::sort(live.begin(), live.end(), guidLess);
        const bool exited = documentSolo.prune([&](Guid128 g) {
            return std::binary_search(live.begin(), live.end(), g, guidLess);
        });
        return exited ? 1u : 0u;
    }
    case 5u: // Clear
        return (count == 0u && data == nullptr) ? (documentSolo.clear() ? 1u : 0u) : kInvalidU32;
    case 6u: // RootCount
        return (count == 0u && data == nullptr) ? static_cast<u32>(documentSolo.rootCount()) : kInvalidU32;
    default:
        return kInvalidU32;
    }
}

FRAME_WASM_EXPORT uint32_t frame_wasm_solo_visibility_v1(editor::VisibilityRow* rows, const uint8_t* guids,
                                                         u32 count, u32 applySolo) {
    if (!count || !rows || count > UINT32_MAX / sizeof(*rows) ||
        (reinterpret_cast<uintptr_t>(rows) % alignof(u32)) != 0 ||
        !validInputBytes(rows, static_cast<size_t>(count) * sizeof(*rows)) || applySolo > 1u) {
        return 0u;
    }
    if (applySolo == 0u) {
        return editor::projectVisibility({rows, count}) ? 1u : 0u;
    }
    if (!documentSolo.active()) {
        return editor::solo::projectSoloVisibilityBytes(documentSolo, nullptr, {rows, count}) ? 1u : 0u;
    }
    if (!guids || count > UINT32_MAX / 16u || !validInputBytes(guids, static_cast<size_t>(count) * 16u)) {
        return 0u;
    }
    const uintptr_t rowBeg = reinterpret_cast<uintptr_t>(rows);
    const uintptr_t rowEnd = rowBeg + static_cast<size_t>(count) * sizeof(*rows);
    const uintptr_t guidBeg = reinterpret_cast<uintptr_t>(guids);
    const uintptr_t guidEnd = guidBeg + static_cast<size_t>(count) * 16u;
    if (rowBeg < guidEnd && guidBeg < rowEnd) return 0u;
    return editor::solo::projectSoloVisibilityBytes(documentSolo, guids, {rows, count}) ? 1u : 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_delete_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    if (!data || bytes < 24u || !validInputBytes(data, bytes)) {
        setLastError("Invalid delete plan");
        return 0u;
    }
    auto readU32 = [&](size_t off) -> u32 {
        u32 v = 0;
        std::memcpy(&v, data + off, sizeof(u32));
        return v;
    };
    const u32 nodeCount      = readU32(0u);
    const u32 requestedCount = readU32(4u);
    const u32 selectionCount = readU32(8u);
    const u32 primarySlot    = readU32(12u);
    const u32 flags          = readU32(16u);
    const u32 soloSlotCount  = readU32(20u);
    if ((flags & ~7u) != 0u) {
        setLastError("Invalid delete plan");
        return 0u;
    }
    const bool deleteSubtrees  = (flags & 1u) != 0u;
    const bool useDocumentSolo = (flags & 2u) != 0u;
    const bool explicitSolo    = (flags & 4u) != 0u;
    if (useDocumentSolo && (soloSlotCount != 0u || explicitSolo)) {
        setLastError("Invalid delete plan");
        return 0u;
    }
    if (!useDocumentSolo && !explicitSolo && soloSlotCount != 0u) {
        setLastError("Invalid delete plan");
        return 0u;
    }
    const bool soloActive = useDocumentSolo ? documentSolo.active() : explicitSolo;
    const u64 nodesBytes = static_cast<u64>(nodeCount) * 8ull;
    const u64 reqBytes   = static_cast<u64>(requestedCount) * 4ull;
    const u64 selBytes   = static_cast<u64>(selectionCount) * 4ull;
    const u64 soloBytes  = useDocumentSolo ? (soloActive ? static_cast<u64>(nodeCount) * 16ull : 0ull)
                                           : static_cast<u64>(soloSlotCount) * 4ull;
    if (24ull + nodesBytes + reqBytes + selBytes + soloBytes != static_cast<u64>(bytes)) {
        setLastError("Invalid delete plan");
        return 0u;
    }

    size_t cursor = 24u;
    std::vector<editor::del::DeleteNode> nodes(nodeCount);
    for (u32 i = 0; i < nodeCount; ++i) {
        u32 parent = kInvalidU32;
        i32 order  = 0;
        std::memcpy(&parent, data + cursor, sizeof(u32));
        std::memcpy(&order, data + cursor + 4u, sizeof(i32));
        cursor += 8u;
        nodes[i] = {parent, order};
    }
    std::vector<u32> requested(requestedCount);
    if (requestedCount) {
        std::memcpy(requested.data(), data + cursor, static_cast<size_t>(reqBytes));
        cursor += static_cast<size_t>(reqBytes);
    }
    std::vector<u32> selection(selectionCount);
    if (selectionCount) {
        std::memcpy(selection.data(), data + cursor, static_cast<size_t>(selBytes));
        cursor += static_cast<size_t>(selBytes);
    }
    std::vector<u32> soloLiveSlots;
    if (useDocumentSolo) {
        if (soloActive) {
            for (u32 i = 0; i < nodeCount; ++i) {
                const Guid128 g = Guid128::fromWireBytes(data + cursor + static_cast<size_t>(i) * 16u);
                if (documentSolo.hasRoot(g)) soloLiveSlots.push_back(i);
            }
            cursor += static_cast<size_t>(soloBytes);
        }
    } else if (soloSlotCount) {
        soloLiveSlots.resize(soloSlotCount);
        std::memcpy(soloLiveSlots.data(), data + cursor, static_cast<size_t>(soloBytes));
        cursor += static_cast<size_t>(soloBytes);
    }

    editor::del::DeletePlan plan;
    const auto status = editor::del::planDelete(
        nodes, requested, selection, primarySlot, soloLiveSlots, {deleteSubtrees, soloActive}, plan);
    if (status == editor::del::Status::InvalidInput) {
        setLastError("Invalid delete plan");
        return 0u;
    }

    const u64 outWords = 7ull + plan.requestedUnique.size() + plan.deleteOrder.size() +
                         plan.afterSelection.size() + plan.detachedChildren.size();
    if (outWords > UINT32_MAX / sizeof(u32)) {
        setLastError("Delete plan exceeds memory");
        return 0u;
    }
    std::vector<u8> out(static_cast<size_t>(outWords * sizeof(u32)), 0u);
    auto writeU32 = [&](size_t& off, u32 v) {
        std::memcpy(out.data() + off, &v, sizeof(u32));
        off += sizeof(u32);
    };
    size_t outOff = 0u;
    writeU32(outOff, static_cast<u32>(status));
    writeU32(outOff, (plan.selectionChanged ? 1u : 0u) | (plan.soloExited ? 2u : 0u));
    writeU32(outOff, plan.afterPrimary);
    writeU32(outOff, static_cast<u32>(plan.requestedUnique.size()));
    writeU32(outOff, static_cast<u32>(plan.deleteOrder.size()));
    writeU32(outOff, static_cast<u32>(plan.afterSelection.size()));
    writeU32(outOff, static_cast<u32>(plan.detachedChildren.size()));
    auto appendVec = [&](const std::vector<u32>& v) {
        if (!v.empty()) {
            std::memcpy(out.data() + outOff, v.data(), v.size() * sizeof(u32));
            outOff += v.size() * sizeof(u32);
        }
    };
    appendVec(plan.requestedUnique);
    appendVec(plan.deleteOrder);
    appendVec(plan.afterSelection);
    appendVec(plan.detachedChildren);
    return storeBytesResult(std::move(out));
}

// Plan object property mutations (name, visible, enabled, competing Camera Enable),
// returning an immutable binary PropertyBatch journal (0 bytes = no-op, handle 0 = error).
FRAME_WASM_EXPORT uint32_t frame_wasm_property_plan_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    if (!data || bytes < 4u || !validInputBytes(data, bytes)) {
        setLastError("Invalid property edit");
        return 0u;
    }
    auto readU32 = [&](size_t& cursor, u32& v) -> bool {
        if (cursor > bytes || bytes - cursor < sizeof(u32)) return false;
        std::memcpy(&v, data + cursor, sizeof(u32));
        cursor += sizeof(u32);
        return true;
    };
    size_t cursor = 0;
    u32 count = 0;
    if (!readU32(cursor, count)) { setLastError("Invalid property edit"); return 0u; }
    if (count == 0u) {
        if (cursor != bytes) { setLastError("Invalid property edit"); return 0u; }
        return storeBytesResult({});
    }
    if (static_cast<u64>(count) * 36ull > bytes - cursor) {
        setLastError("Invalid property edit");
        return 0u;
    }
    std::vector<editor::property::PropertyRequest> requests;
    requests.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        if (bytes - cursor < 36u) { setLastError("Invalid property edit"); return 0u; }
        editor::property::PropertyRequest req{};
        req.owner = Guid128::fromWireBytes(data + cursor);
        cursor += 16u;
        u32 beforeLen = 0, afterLen = 0;
        if (!readU32(cursor, req.beforeFlags) || !readU32(cursor, req.mask) ||
            !readU32(cursor, req.afterFlags) || !readU32(cursor, beforeLen) ||
            !readU32(cursor, afterLen)) {
            setLastError("Invalid property edit");
            return 0u;
        }
        if (static_cast<u64>(beforeLen) + static_cast<u64>(afterLen) > bytes - cursor) {
            setLastError("Invalid property edit");
            return 0u;
        }
        if ((req.mask & editor::property::Name) == 0u && (beforeLen != 0u || afterLen != 0u)) {
            setLastError("Invalid property edit");
            return 0u;
        }
        req.beforeName = {reinterpret_cast<const char*>(data + cursor), beforeLen};
        cursor += beforeLen;
        req.afterName = {reinterpret_cast<const char*>(data + cursor), afterLen};
        cursor += afterLen;
        requests.push_back(req);
    }
    if (cursor != bytes) { setLastError("Invalid property edit"); return 0u; }

    editor::property::PropertyBatch batch;
    const auto status = editor::property::planPropertyEdits(requests, batch);
    if (status == editor::property::PlanStatus::InvalidName) {
        setLastError("Invalid native name");
        return 0u;
    }
    if (status != editor::property::PlanStatus::Ok) {
        setLastError("Invalid property edit");
        return 0u;
    }
    if (batch.empty()) return storeBytesResult({});
    std::vector<u8> out;
    if (!editor::property::encodePropertyBatch(batch, out)) {
        setLastError("Invalid property edit");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Validate live or projected property states against an immutable PropertyBatch blob
// and return resolved target writes for Undo (inverse=1) or Redo (inverse=0).
FRAME_WASM_EXPORT uint32_t frame_wasm_property_replay_v1(const uint8_t* data, u32 bytes, u32 inverse) {
    setLastError("");
    if (inverse > 1u || !data || bytes < 4u || !validInputBytes(data, bytes)) {
        setLastError("Invalid property history record");
        return 0u;
    }
    auto readU32 = [&](size_t& cursor, u32& v) -> bool {
        if (cursor > bytes || bytes - cursor < sizeof(u32)) return false;
        std::memcpy(&v, data + cursor, sizeof(u32));
        cursor += sizeof(u32);
        return true;
    };
    size_t cursor = 0;
    u32 blobLen = 0;
    if (!readU32(cursor, blobLen) || blobLen == 0u || blobLen > bytes - cursor) {
        setLastError("Invalid property history record");
        return 0u;
    }
    editor::property::PropertyBatch batch;
    if (!editor::property::decodePropertyBatch({data + cursor, blobLen}, batch)) {
        setLastError("Invalid property history record");
        return 0u;
    }
    cursor += blobLen;

    std::vector<u8> out;
    auto appendU32 = [&](u32 v) {
        const size_t at = out.size();
        out.resize(at + sizeof(u32));
        std::memcpy(out.data() + at, &v, sizeof(u32));
    };
    appendU32(static_cast<u32>(batch.edits.size()));

    for (const auto& edit : batch.edits) {
        u32 liveFlags = 0, liveNameLen = 0;
        if (!readU32(cursor, liveFlags) || !readU32(cursor, liveNameLen) ||
            liveNameLen > bytes - cursor) {
            setLastError("Invalid property history record");
            return 0u;
        }
        if ((edit.mask & editor::property::Name) == 0u && liveNameLen != 0u) {
            setLastError("Invalid property history record");
            return 0u;
        }
        const std::string_view liveName{reinterpret_cast<const char*>(data + cursor), liveNameLen};
        cursor += liveNameLen;

        editor::property::PropertyTarget target{};
        if (liveFlags == kInvalidU32 ||
            !editor::property::resolvePropertyEdit(edit, {liveFlags, liveName}, inverse != 0u, target)) {
            setLastError("Property history no longer matches this document");
            return 0u;
        }
        appendU32(target.mask);
        appendU32(target.flags);
        const u32 outNameLen = (target.mask & editor::property::Name) ? static_cast<u32>(target.name.size()) : 0u;
        appendU32(outNameLen);
        if (outNameLen) out.insert(out.end(), target.name.begin(), target.name.end());
    }
    if (cursor != bytes) {
        setLastError("Invalid property history record");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Resolve a Browser flag-paint gesture into a committed PropertyBatch (commit=1)
// or exact rollback batch restoring initial pre-gesture values (commit=0).
FRAME_WASM_EXPORT uint32_t frame_wasm_property_paint_v1(const uint8_t* data, u32 bytes, u32 enable, u32 commit) {
    setLastError("");
    if (enable > 1u || commit > 1u || (bytes % 24u) != 0u || (bytes && (!data || !validInputBytes(data, bytes)))) {
        setLastError("Invalid property paint state");
        return 0u;
    }
    const u32 count = bytes / 24u;
    if (count == 0u) return storeBytesResult({});
    std::vector<editor::property::PaintRow> rows;
    rows.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        const u8* row = data + static_cast<size_t>(i) * 24u;
        const Guid128 owner = Guid128::fromWireBytes(row);
        u32 before = 0, current = 0;
        std::memcpy(&before, row + 16u, 4u);
        std::memcpy(&current, row + 20u, 4u);
        if (before > 1u || current > 1u) {
            setLastError("Invalid property paint state");
            return 0u;
        }
        rows.push_back({owner, before != 0u, current != 0u});
    }
    editor::property::PropertyBatch batch;
    if (!editor::property::finishPropertyPaint(enable != 0u, rows, commit != 0u, batch)) {
        setLastError("Invalid property paint state");
        return 0u;
    }
    if (batch.empty()) return storeBytesResult({});
    std::vector<u8> out;
    if (!editor::property::encodePropertyBatch(batch, out)) {
        setLastError("Invalid property paint state");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Plan a TransformBatch from binary request + frozen-pivot records and emit
// an immutable FTB\x01 wire blob (or empty bytes on no-op).
FRAME_WASM_EXPORT uint32_t frame_wasm_transform_plan_v1(const uint8_t* data, u32 bytes) {
    using namespace editor::transform;
    setLastError("");
    if (!data || bytes < 8u || (reinterpret_cast<uintptr_t>(data) % 8u) != 0u || !validInputBytes(data, bytes)) {
        setLastError("Invalid transform batch");
        return 0u;
    }
    size_t cursor = 0u;
    auto readU32 = [&](u32& v) -> bool {
        if (cursor > bytes || bytes - cursor < 4u) return false;
        std::memcpy(&v, data + cursor, 4u);
        cursor += 4u;
        return true;
    };
    auto readPacked = [&](editor::PackedFrame& p) -> bool {
        if (cursor > bytes || bytes - cursor < sizeof(editor::PackedFrame)) return false;
        std::memcpy(p.data(), data + cursor, sizeof(editor::PackedFrame));
        cursor += sizeof(editor::PackedFrame);
        return true;
    };

    u32 reqCount = 0u, frozenCount = 0u;
    if (!readU32(reqCount) || !readU32(frozenCount)) {
        setLastError("Invalid transform batch");
        return 0u;
    }
    if (reqCount == 0u && frozenCount == 0u) {
        if (cursor != bytes) { setLastError("Invalid transform batch"); return 0u; }
        return storeBytesResult({});
    }
    if (static_cast<u64>(reqCount) * 24ull > bytes - cursor) {
        setLastError("Invalid transform batch");
        return 0u;
    }
    std::vector<TransformRequest> reqs;
    reqs.reserve(reqCount);
    constexpr u32 kAllowedReqFlags = kBatchChannelMask | BeforePivotPresent | AfterPivotPresent |
                                     BeforeProjPresent | AfterProjPresent;
    for (u32 i = 0u; i < reqCount; ++i) {
        if (bytes - cursor < 24u) { setLastError("Invalid transform batch"); return 0u; }
        TransformRequest r{};
        r.owner = Guid128::fromWireBytes(data + cursor);
        cursor += 16u;
        u32 flags = 0u, pad = 0u;
        if (!readU32(flags) || !readU32(pad) || pad != 0u || (flags & ~kAllowedReqFlags) != 0u) {
            setLastError("Invalid transform batch");
            return 0u;
        }
        r.mask = flags & kBatchChannelMask;
        r.beforePivotPresent = (flags & BeforePivotPresent) != 0u;
        r.afterPivotPresent  = (flags & AfterPivotPresent) != 0u;
        r.beforeProjPresent  = (flags & BeforeProjPresent) != 0u;
        r.afterProjPresent   = (flags & AfterProjPresent) != 0u;
        if (r.mask & Local) {
            editor::PackedFrame b{}, a{};
            if (!readPacked(b) || !readPacked(a)) { setLastError("Invalid transform batch"); return 0u; }
            r.beforeLocal = SceneFrame::fromMm(b);
            r.afterLocal  = SceneFrame::fromMm(a);
        }
        if (r.mask & Pivot) {
            if (r.beforePivotPresent) {
                editor::PackedFrame b{};
                if (!readPacked(b)) { setLastError("Invalid transform batch"); return 0u; }
                r.beforePivot = SceneFrame::fromMm(b);
            }
            if (r.afterPivotPresent) {
                editor::PackedFrame a{};
                if (!readPacked(a)) { setLastError("Invalid transform batch"); return 0u; }
                r.afterPivot = SceneFrame::fromMm(a);
            }
        } else if (r.beforePivotPresent || r.afterPivotPresent) {
            setLastError("Invalid transform batch");
            return 0u;
        }
        if (r.mask & Projection) {
            if (r.beforeProjPresent && !readPacked(r.beforeProj)) { setLastError("Invalid transform batch"); return 0u; }
            if (r.afterProjPresent && !readPacked(r.afterProj)) { setLastError("Invalid transform batch"); return 0u; }
        } else if (r.beforeProjPresent || r.afterProjPresent) {
            setLastError("Invalid transform batch");
            return 0u;
        }
        reqs.push_back(r);
    }

    if (static_cast<u64>(frozenCount) * 24ull > bytes - cursor) {
        setLastError("Invalid transform batch");
        return 0u;
    }
    std::vector<FrozenPivot> frozen;
    frozen.reserve(frozenCount);
    for (u32 i = 0u; i < frozenCount; ++i) {
        if (bytes - cursor < 24u) { setLastError("Invalid transform batch"); return 0u; }
        FrozenPivot fp{};
        fp.owner = Guid128::fromWireBytes(data + cursor);
        cursor += 16u;
        u32 fflags = 0u, pad = 0u;
        if (!readU32(fflags) || !readU32(pad) || pad != 0u || (fflags & ~FrozenHasFrame) != 0u) {
            setLastError("Invalid transform batch");
            return 0u;
        }
        fp.hasFrame = (fflags & FrozenHasFrame) != 0u;
        if (fp.hasFrame) {
            editor::PackedFrame f{};
            if (!readPacked(f)) { setLastError("Invalid transform batch"); return 0u; }
            fp.frame = SceneFrame::fromMm(f);
        }
        frozen.push_back(fp);
    }
    if (cursor != bytes) {
        setLastError("Invalid transform batch");
        return 0u;
    }

    TransformBatch batch;
    const BatchPlanStatus st = planTransformBatch(reqs, frozen, batch);
    if (st != BatchPlanStatus::Ok) {
        setLastError(st == BatchPlanStatus::NonFinite ? "Transform exceeds finite Float64 range" : "Invalid transform batch");
        return 0u;
    }
    if (batch.empty()) return storeBytesResult({});
    std::vector<u8> out;
    if (!encodeTransformBatch(batch, out)) {
        setLastError("Invalid transform batch");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Validate live/projected transform states against an immutable FTB\x01 blob and
// emit exact target frames for Undo (inverse=1) or Redo (inverse=0).
FRAME_WASM_EXPORT uint32_t frame_wasm_transform_replay_v1(const uint8_t* data, u32 bytes, u32 inverse) {
    using namespace editor::transform;
    setLastError("");
    if (inverse > 1u || !data || bytes < 8u || (reinterpret_cast<uintptr_t>(data) % 8u) != 0u ||
        !validInputBytes(data, bytes)) {
        setLastError("Invalid transform history record");
        return 0u;
    }
    size_t cursor = 0u;
    auto readU32 = [&](u32& v) -> bool {
        if (cursor > bytes || bytes - cursor < 4u) return false;
        std::memcpy(&v, data + cursor, 4u);
        cursor += 4u;
        return true;
    };
    auto readPacked = [&](editor::PackedFrame& p) -> bool {
        if (cursor > bytes || bytes - cursor < sizeof(editor::PackedFrame)) return false;
        std::memcpy(p.data(), data + cursor, sizeof(editor::PackedFrame));
        cursor += sizeof(editor::PackedFrame);
        return true;
    };

    u32 blobLen = 0u, pad = 0u;
    if (!readU32(blobLen) || !readU32(pad) || pad != 0u || blobLen > bytes - cursor) {
        setLastError("Invalid transform history record");
        return 0u;
    }
    TransformBatch batch;
    if (!decodeTransformBatch({data + cursor, blobLen}, batch)) {
        setLastError("Invalid transform history record");
        return 0u;
    }
    cursor += blobLen;
    const size_t alignPad = (8u - (cursor & 7u)) & 7u;
    if (alignPad > bytes - cursor) {
        setLastError("Invalid transform history record");
        return 0u;
    }
    for (size_t k = 0u; k < alignPad; ++k) {
        if (data[cursor + k] != 0u) { setLastError("Invalid transform history record"); return 0u; }
    }
    cursor += alignPad;

    std::vector<u8> out;
    out.reserve(8u + batch.edits.size() * 104u);
    auto appendU32 = [&](u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    };
    auto appendPacked = [&](const editor::PackedFrame& p) {
        const size_t at = out.size();
        out.resize(at + sizeof(editor::PackedFrame));
        std::memcpy(out.data() + at, p.data(), sizeof(editor::PackedFrame));
    };
    appendU32(static_cast<u32>(batch.edits.size()));
    appendU32(static_cast<u32>(batch.frozenPivots.size()));

    for (const auto& edit : batch.edits) {
        u32 liveStatus = 0u, livePad = 0u;
        if (!readU32(liveStatus) || !readU32(livePad) || livePad != 0u) {
            setLastError("Invalid transform history record");
            return 0u;
        }
        if (liveStatus == kInvalidU32) {
            setLastError("Transform history no longer matches this document");
            return 0u;
        }
        if ((liveStatus & ~(AllowLocalDrift | (1u << 8) | (1u << 9))) != 0u) {
            setLastError("Invalid transform history record");
            return 0u;
        }
        TransformState cur{};
        cur.liveFlags    = liveStatus & AllowLocalDrift;
        cur.pivotPresent = (liveStatus & (1u << 8)) != 0u;
        cur.projPresent  = (liveStatus & (1u << 9)) != 0u;
        if (edit.mask & Local) {
            editor::PackedFrame l{};
            if (!readPacked(l)) { setLastError("Invalid transform history record"); return 0u; }
            cur.local = SceneFrame::fromMm(l);
        }
        if ((edit.mask & Pivot) && cur.pivotPresent) {
            editor::PackedFrame p{};
            if (!readPacked(p)) { setLastError("Invalid transform history record"); return 0u; }
            cur.pivot = SceneFrame::fromMm(p);
        }
        if ((edit.mask & Projection) && cur.projPresent) {
            if (!readPacked(cur.proj)) { setLastError("Invalid transform history record"); return 0u; }
        }
        TransformTarget target{};
        if (!resolveTransformEdit(edit, cur, inverse != 0u, target)) {
            setLastError("Transform history no longer matches this document");
            return 0u;
        }
        const u32 outFlags = target.mask | (target.pivotPresent ? (1u << 8) : 0u) |
                             (target.projPresent ? (1u << 9) : 0u);
        appendU32(outFlags);
        appendU32(0u);
        if (target.mask & Local) appendPacked(target.local.packedMm());
        if ((target.mask & Pivot) && target.pivotPresent) appendPacked(target.pivot.packedMm());
        if ((target.mask & Projection) && target.projPresent) appendPacked(target.proj);
    }
    if (cursor != bytes) {
        setLastError("Invalid transform history record");
        return 0u;
    }
    for (const auto& fp : batch.frozenPivots) {
        u8 rawGuid[16];
        fp.owner.toWireBytes(rawGuid);
        out.insert(out.end(), rawGuid, rawGuid + 16u);
        appendU32(fp.hasFrame ? FrozenHasFrame : 0u);
        appendU32(0u);
        if (fp.hasFrame) appendPacked(fp.frame.packedMm());
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT double frame_wasm_reveal_row_v1(double scroll, double extent, double top, double height) {
    return editor::revealRow(scroll, extent, top, height);
}

// Input is a slot and an order key per row. The count and sorted slots
// are the result. Reuse the first scratch key for the primary slot.
static uint32_t selectRows(editor::SelectionRow* rows, uint32_t count, bool toggle) {
    static_assert(sizeof(editor::SelectionRow) == 8);
    if (!rows && !count && !toggle) return editor::orderSelection({}).count;
    if (!rows || !count || count > UINT32_MAX / sizeof(editor::SelectionRow) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::SelectionRow) ||
        !validInputBytes(rows, count * sizeof(editor::SelectionRow))) return 0;
    const auto plan = editor::orderSelection({rows, count}, toggle);
    if (plan.count) rows[0].order = static_cast<int32_t>(plan.primary);
    return plan.count;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_order_selection_v1(editor::SelectionRow* rows, uint32_t count) {
    return selectRows(rows, count, false);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_toggle_selection_v1(editor::SelectionRow* rows, uint32_t count) {
    return selectRows(rows, count, true);
}

static std::span<editor::MoveRow> browserRows(editor::MoveRow* rows, uint32_t count) {
    static_assert(sizeof(editor::MoveRow) == 12);
    if (!rows || !count || reinterpret_cast<uintptr_t>(rows) % alignof(editor::MoveRow) ||
        count > UINT32_MAX / sizeof(editor::MoveRow) ||
        !validInputBytes(rows, count * sizeof(editor::MoveRow))) return {};
    return {rows, count};
}

FRAME_WASM_EXPORT uint32_t frame_wasm_move_rows_v1(editor::MoveRow* rows, uint32_t count,
                                                   uint32_t target, int32_t zone) {
    return editor::moveRows(browserRows(rows, count), target, zone);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_instance_local_v1(double* pivot) {
    if (!positionSpan(pivot, 16)) return 0;
    Mat4d input{}, output{};
    std::memcpy(input.m, pivot, sizeof(input.m));
    if (input.m[3] || input.m[7] || input.m[11] || input.m[15] != 1 ||
        !InstanceParams::localizeFrame(input, output)) return 0;
    const auto packed = output.packedAffine();
    std::memcpy(pivot, packed.data(), sizeof(packed));
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_instance_source_v1(int32_t object, int32_t file) {
    return InstanceParams::sourceWrites(object, file);
}

// =============================================================================
// U4j Unified Copy / Paste / Duplicate Binary WASM ABI
// =============================================================================

namespace {

inline u32 rdU32(const uint8_t* p) noexcept { u32 v; std::memcpy(&v, p, 4); return v; }
inline i32 rdI32(const uint8_t* p) noexcept { i32 v; std::memcpy(&v, p, 4); return v; }
inline f64 rdF64(const uint8_t* p) noexcept { f64 v; std::memcpy(&v, p, 8); return v; }

inline void wrU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}
inline void wrGuid(std::vector<u8>& out, const Guid128& g) {
    const size_t at = out.size();
    out.resize(at + 16);
    g.toWireBytes(out.data() + at);
}
inline void wrFrame(std::vector<u8>& out, const editor::PackedFrame& f) {
    const size_t at = out.size();
    out.resize(at + 96);
    std::memcpy(out.data() + at, f.data(), 96);
}

bool decodeCopySceneNodes(const uint8_t*& cur, u32 count, std::vector<editor::copy::SceneNode>& out) {
    out.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto& nd = out[i];
        nd.guid = Guid128::fromWireBytes(cur); cur += 16;
        nd.parent = rdU32(cur); cur += 4;
        nd.order = rdI32(cur); cur += 4;
        const u8 kind = cur[0];
        const u8 flags = cur[1];
        const u8 resolvedWorld = cur[2];
        if (kind > static_cast<u8>(editor::copy::NodeKind::Instance) ||
            (flags & ~7u) != 0u || resolvedWorld > 1u ||
            cur[3] != 0u || cur[4] != 0u || cur[5] != 0u || cur[6] != 0u || cur[7] != 0u) {
            return false;
        }
        cur += 8;
        nd.kind = static_cast<editor::copy::NodeKind>(kind);
        nd.flags = flags;
        nd.resolvedWorld = resolvedWorld;
        for (u32 k = 0; k < 12; ++k) {
            nd.local[k] = rdF64(cur);
            cur += 8;
        }
    }
    return true;
}

bool decodeCopyRefs(const uint8_t*& cur, u32 count, std::vector<editor::copy::ObjectRef>& out) {
    out.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto& r = out[i];
        r.ownerSlot = rdU32(cur); cur += 4;
        const u32 kind = rdU32(cur); cur += 4;
        if (kind > static_cast<u32>(editor::copy::RefKind::PhysicsCollider)) return false;
        r.kind = static_cast<editor::copy::RefKind>(kind);
        r.target = Guid128::fromWireBytes(cur); cur += 16;
    }
    return true;
}

std::vector<u8> encodeCopyPlan(editor::copy::Status st, const editor::copy::CopyPlan& plan) {
    const u32 mc = static_cast<u32>(plan.members.size());
    const u32 rc = static_cast<u32>(plan.resolvedRefs.size());
    const u32 sc = static_cast<u32>(plan.selectedMemberIdx.size());
    std::vector<u8> out;
    out.reserve(40u + static_cast<size_t>(mc) * 164u + static_cast<size_t>(sc) * 4u + static_cast<size_t>(rc) * 24u);
    wrU32(out, 0x4F505043u); // 'CPPO'
    wrU32(out, static_cast<u32>(st));
    wrU32(out, plan.cut);
    wrU32(out, plan.unitePasteParent);
    wrU32(out, plan.uniteParentFellBack ? 1u : 0u);
    wrU32(out, mc);
    wrU32(out, rc);
    wrU32(out, sc);
    wrU32(out, plan.primaryMemberIdx);
    wrU32(out, 0u);
    for (const auto& m : plan.members) {
        wrU32(out, m.sourceSlot);
        wrU32(out, m.authoredRank);
        wrU32(out, m.rootOrdinal);
        out.push_back(m.destFlags);
        out.push_back(m.overrideLocal ? 1u : 0u);
        out.push_back(0u);
        out.push_back(0u);
        wrGuid(out, m.sourceGuid);
        wrGuid(out, m.destGuid);
        wrGuid(out, m.destParent);
        wrFrame(out, m.destLocal);
    }
    for (u32 idx : plan.authoredMembers) wrU32(out, idx);
    for (u32 idx : plan.selectedMemberIdx) wrU32(out, idx);
    for (const auto& r : plan.resolvedRefs) {
        wrU32(out, r.refIndex);
        wrU32(out, static_cast<u32>(r.resolution));
        wrGuid(out, r.destTarget);
    }
    return out;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_clipboard_capture_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 16u) {
        setLastError("Invalid clipboard capture buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x50435043u || rdU32(ptr + 4) != 0u) { // 'CPCP'
        setLastError("Invalid clipboard capture header");
        return 0u;
    }
    const u32 nodeCount = rdU32(ptr + 8);
    const u32 selCount = rdU32(ptr + 12);
    const uint64_t expected = 16ull + static_cast<uint64_t>(nodeCount) * 8ull + static_cast<uint64_t>(selCount) * 4ull;
    if (expected != bytes) {
        setLastError("Invalid clipboard capture payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 16;
    std::vector<editor::copy::SceneNode> nodes(nodeCount);
    for (u32 i = 0; i < nodeCount; ++i) {
        nodes[i].parent = rdU32(cur); cur += 4;
        nodes[i].order = rdI32(cur); cur += 4;
    }
    std::vector<u32> sel(selCount);
    for (u32 i = 0; i < selCount; ++i) {
        sel[i] = rdU32(cur); cur += 4;
    }
    editor::copy::CapturePlan plan{};
    const auto st = editor::copy::planClipboardCapture(nodes, sel, plan);
    const u32 rc = static_cast<u32>(plan.roots.size());
    const u32 mc = static_cast<u32>(plan.installOrder.size());
    std::vector<u8> out;
    out.reserve(16u + static_cast<size_t>(rc) * 4u + static_cast<size_t>(mc) * 13u);
    wrU32(out, 0x4F435043u); // 'CPCO'
    wrU32(out, static_cast<u32>(st));
    wrU32(out, rc);
    wrU32(out, mc);
    for (u32 v : plan.roots) wrU32(out, v);
    for (u32 v : plan.authoredOrder) wrU32(out, v);
    for (u32 v : plan.installOrder) wrU32(out, v);
    for (u32 v : plan.flatRank) wrU32(out, v);
    out.insert(out.end(), plan.isRootMask.begin(), plan.isRootMask.end());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_copy_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 32u) {
        setLastError("Invalid copy plan buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x4C505043u) { // 'CPPL'
        setLastError("Invalid copy plan magic");
        return 0u;
    }
    const u32 mode = rdU32(ptr + 4);
    if (mode > 1u) {
        setLastError("Invalid copy plan mode");
        return 0u;
    }
    const u32 nodeCount = rdU32(ptr + 8);
    const u32 refCount = rdU32(ptr + 12);
    const u32 reqCount = rdU32(ptr + 16);
    const u32 targetSlot = rdU32(ptr + 20);
    const i32 zone = rdI32(ptr + 24);
    const u32 freshGuidCount = rdU32(ptr + 28);
    const uint64_t expected = 32ull
        + static_cast<uint64_t>(nodeCount) * 128ull
        + static_cast<uint64_t>(refCount) * 24ull
        + static_cast<uint64_t>(freshGuidCount) * 16ull
        + static_cast<uint64_t>(reqCount) * 4ull;
    if (expected != bytes) {
        setLastError("Invalid copy plan payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 32;
    std::vector<editor::copy::SceneNode> nodes;
    std::vector<editor::copy::ObjectRef> refs;
    if (!decodeCopySceneNodes(cur, nodeCount, nodes) || !decodeCopyRefs(cur, refCount, refs)) {
        setLastError("Invalid copy plan node or reference record");
        return 0u;
    }
    std::vector<Guid128> fresh(freshGuidCount);
    for (u32 i = 0; i < freshGuidCount; ++i) {
        fresh[i] = Guid128::fromWireBytes(cur);
        cur += 16;
    }
    std::vector<u32> req(reqCount);
    for (u32 i = 0; i < reqCount; ++i) {
        req[i] = rdU32(cur);
        cur += 4;
    }
    editor::copy::CopyPlan plan{};
    const auto st = (mode == 0u)
        ? editor::copy::planDuplicate(nodes, refs, req, fresh, plan)
        : editor::copy::planCopyDrop(nodes, refs, req, targetSlot, zone, fresh, plan);
    return storeBytesResult(encodeCopyPlan(st, plan));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_paste_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 32u) {
        setLastError("Invalid paste plan buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x53505043u) { // 'CPPS'
        setLastError("Invalid paste plan magic");
        return 0u;
    }
    const u32 flags = rdU32(ptr + 4);
    if ((flags & ~1u) != 0u) {
        setLastError("Invalid paste plan flags");
        return 0u;
    }
    const bool hasUniteWorld = (flags & 1u) != 0u;
    const u32 destNodeCount = rdU32(ptr + 8);
    const u32 destRefCount = rdU32(ptr + 12);
    const u32 destSelCount = rdU32(ptr + 16);
    const u32 clipNodeCount = rdU32(ptr + 20);
    const u32 clipRefCount = rdU32(ptr + 24);
    const u32 freshGuidCount = rdU32(ptr + 28);
    const uint64_t expected = 32ull
        + (hasUniteWorld ? 96ull : 0ull)
        + static_cast<uint64_t>(destNodeCount) * 128ull
        + static_cast<uint64_t>(destRefCount) * 24ull
        + static_cast<uint64_t>(clipNodeCount) * 128ull
        + static_cast<uint64_t>(clipRefCount) * 24ull
        + static_cast<uint64_t>(freshGuidCount) * 16ull
        + static_cast<uint64_t>(destSelCount) * 4ull;
    if (expected != bytes) {
        setLastError("Invalid paste plan payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 32;
    editor::PackedFrame uniteWorld{};
    if (hasUniteWorld) {
        for (u32 k = 0; k < 12; ++k) {
            uniteWorld[k] = rdF64(cur);
            cur += 8;
        }
    }
    std::vector<editor::copy::SceneNode> destNodes, clipNodes;
    std::vector<editor::copy::ObjectRef> destRefs, clipRefs;
    if (!decodeCopySceneNodes(cur, destNodeCount, destNodes) ||
        !decodeCopyRefs(cur, destRefCount, destRefs) ||
        !decodeCopySceneNodes(cur, clipNodeCount, clipNodes) ||
        !decodeCopyRefs(cur, clipRefCount, clipRefs)) {
        setLastError("Invalid paste plan node or reference record");
        return 0u;
    }
    std::vector<Guid128> fresh(freshGuidCount);
    for (u32 i = 0; i < freshGuidCount; ++i) {
        fresh[i] = Guid128::fromWireBytes(cur);
        cur += 16;
    }
    std::vector<u32> destSel(destSelCount);
    for (u32 i = 0; i < destSelCount; ++i) {
        destSel[i] = rdU32(cur);
        cur += 4;
    }
    editor::copy::CopyPlan plan{};
    const auto st = editor::copy::planPaste(
        destNodes, destRefs, destSel, clipNodes, clipRefs, fresh,
        hasUniteWorld ? &uniteWorld : nullptr, plan);
    return storeBytesResult(encodeCopyPlan(st, plan));
}

namespace {

bool decodeConvertSceneNodes(const uint8_t*& cur, u32 count, std::vector<editor::convert::SceneNode>& out) {
    out.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto& n = out[i];
        n.parent = rdU32(cur);
        n.order  = rdI32(cur + 4);
        const u32 kindRaw = rdU32(cur + 8);
        if (kindRaw > 18u && kindRaw != 255u) return false;
        n.kind   = static_cast<editor::convert::ConvertKind>(kindRaw);
        n.flags  = rdU32(cur + 12);
        cur += 16;
    }
    return true;
}

bool decodeConvertRefs(const uint8_t*& cur, u32 count, std::vector<editor::convert::RefEdge>& out) {
    out.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto& r = out[i];
        r.ownerSlot  = rdU32(cur);
        r.targetSlot = rdU32(cur + 4);
        const u32 rk = rdU32(cur + 8);
        if (rk > 3u) return false;
        r.kind = static_cast<editor::convert::RefKind>(rk);
        cur += 12;
    }
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_convert_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 44u) {
        setLastError("Invalid convert plan buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x4C505643u) { // 'CVPL'
        setLastError("Invalid convert plan magic");
        return 0u;
    }
    const u32 nodeCount            = rdU32(ptr + 4);
    const u32 refCount             = rdU32(ptr + 8);
    const u32 consumedCount        = rdU32(ptr + 12);
    const u32 soloCount            = rdU32(ptr + 16);
    const u32 targetSlot           = rdU32(ptr + 20);
    const u32 ownerSlot            = rdU32(ptr + 24);
    const u32 liftExternalDestSlot = rdU32(ptr + 28);
    const u32 liftNestedDestSlot   = rdU32(ptr + 32);
    const u32 optFlags             = rdU32(ptr + 36);
    const u32 reserved             = rdU32(ptr + 40);
    if (reserved != 0u || (optFlags & ~127u) != 0u) {
        setLastError("Invalid convert plan options");
        return 0u;
    }
    const uint64_t expected = 44ull
        + static_cast<uint64_t>(nodeCount) * 16ull
        + static_cast<uint64_t>(refCount) * 12ull
        + static_cast<uint64_t>(consumedCount) * 4ull
        + static_cast<uint64_t>(soloCount) * 4ull;
    if (expected != bytes) {
        setLastError("Invalid convert plan payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 44;
    std::vector<editor::convert::SceneNode> nodes;
    std::vector<editor::convert::RefEdge> refs;
    if (!decodeConvertSceneNodes(cur, nodeCount, nodes) || !decodeConvertRefs(cur, refCount, refs)) {
        setLastError("Invalid convert plan node or reference record");
        return 0u;
    }
    std::vector<u32> consumed(consumedCount);
    for (u32 i = 0; i < consumedCount; ++i) { consumed[i] = rdU32(cur); cur += 4; }
    std::vector<u32> solo(soloCount);
    for (u32 i = 0; i < soloCount; ++i) { solo[i] = rdU32(cur); cur += 4; }

    editor::convert::CleanupOptions opts{};
    opts.ownerSlot                     = ownerSlot;
    opts.liftExternalDestSlot          = liftExternalDestSlot;
    opts.liftNestedDestSlot            = liftNestedDestSlot;
    opts.removeAllDescendants          = (optFlags & 1u) != 0u;
    opts.expandConsumedSubtrees        = (optFlags & 2u) != 0u;
    opts.liftNonConsumedDirectChildren = (optFlags & 4u) != 0u;
    opts.includeOwnerInDelete          = (optFlags & 8u) != 0u;
    opts.soloActive                    = (optFlags & 16u) != 0u;
    const bool allowPlainMeshRecognize = (optFlags & 32u) != 0u;
    const bool cleanupOnly             = (optFlags & 64u) != 0u;

    editor::convert::ConvertPlan plan{};
    editor::convert::Status st = editor::convert::Status::Ok;
    if (cleanupOnly) {
        plan.action = editor::convert::ConvertAction::NoOp;
        st = editor::convert::planConsumedCleanup(nodes, refs, consumed, solo, opts, plan.cleanup);
    } else {
        st = editor::convert::planConvert(nodes, refs, targetSlot, consumed, solo, opts, allowPlainMeshRecognize, plan);
    }

    const u32 lc = static_cast<u32>(plan.cleanup.liftOps.size());
    const u32 dc = static_cast<u32>(plan.cleanup.deleteOrder.size());
    const u32 fc = static_cast<u32>(plan.cleanup.targetFreezeSlots.size());
    const u32 km = static_cast<u32>(plan.cleanup.keepExternalMask.size());
    std::vector<u8> out;
    out.reserve(28u + static_cast<size_t>(lc) * 8u + static_cast<size_t>(dc + fc) * 4u + static_cast<size_t>(km));
    wrU32(out, 0x4F505643u); // 'CVPO'
    wrU32(out, static_cast<u32>(st));
    wrU32(out, static_cast<u32>(plan.action));
    wrU32(out, lc);
    wrU32(out, dc);
    wrU32(out, fc);
    wrU32(out, (plan.cleanup.soloExited ? 1u : 0u) | (km > 0u ? 2u : 0u));
    for (const auto& op : plan.cleanup.liftOps) {
        wrU32(out, op.slot);
        wrU32(out, op.destParentSlot);
    }
    for (u32 s : plan.cleanup.deleteOrder) wrU32(out, s);
    for (u32 s : plan.cleanup.targetFreezeSlots) wrU32(out, s);
    if (km > 0u) out.insert(out.end(), plan.cleanup.keepExternalMask.begin(), plan.cleanup.keepExternalMask.end());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_connect_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 16u) {
        setLastError("Invalid connect plan buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x4C504E43u) { // 'CNPL'
        setLastError("Invalid connect plan magic");
        return 0u;
    }
    const u32 nodeCount = rdU32(ptr + 4);
    const u32 reqCount  = rdU32(ptr + 8);
    const u32 reserved  = rdU32(ptr + 12);
    if (reserved != 0u) {
        setLastError("Invalid connect plan header");
        return 0u;
    }
    const uint64_t expected = 16ull
        + static_cast<uint64_t>(nodeCount) * 16ull
        + static_cast<uint64_t>(reqCount) * 4ull;
    if (expected != bytes) {
        setLastError("Invalid connect plan payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 16;
    std::vector<editor::convert::SceneNode> nodes;
    if (!decodeConvertSceneNodes(cur, nodeCount, nodes)) {
        setLastError("Invalid connect plan node record");
        return 0u;
    }
    std::vector<u32> req(reqCount);
    for (u32 i = 0; i < reqCount; ++i) { req[i] = rdU32(cur); cur += 4; }

    editor::convert::ConnectPlan plan{};
    const auto st = editor::convert::planConnect(nodes, req, plan);
    size_t stepWords = 0u;
    for (const auto& step : plan.steps) stepWords += 3u + step.slots.size();
    std::vector<u8> out;
    out.reserve(20u + (plan.roots.size() + stepWords) * 4u);
    wrU32(out, 0x4F504E43u); // 'CNPO'
    wrU32(out, static_cast<u32>(st));
    wrU32(out, static_cast<u32>(plan.roots.size()));
    wrU32(out, static_cast<u32>(plan.steps.size()));
    wrU32(out, plan.allInstances ? 1u : 0u);
    for (u32 r : plan.roots) wrU32(out, r);
    for (const auto& step : plan.steps) {
        wrU32(out, static_cast<u32>(step.kind));
        wrU32(out, static_cast<u32>(step.singleAction));
        wrU32(out, static_cast<u32>(step.slots.size()));
        for (u32 s : step.slots) wrU32(out, s);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_bake_local_origin_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError("");
    if (!validInputBytes(ptr, bytes) || bytes < 232u) {
        setLastError("Invalid local origin bake buffer");
        return 0u;
    }
    if (rdU32(ptr) != 0x4F4C4B42u) { // 'BKLO'
        setLastError("Invalid local origin bake magic");
        return 0u;
    }
    const u32 childCount = rdU32(ptr + 4);
    if (rdU32(ptr + 8) != 0u || rdU32(ptr + 12) != 0u) {
        setLastError("Invalid local origin bake header");
        return 0u;
    }
    const uint64_t expected = 232ull + static_cast<uint64_t>(childCount) * 96ull;
    if (expected != bytes) {
        setLastError("Invalid local origin bake payload length");
        return 0u;
    }
    const uint8_t* cur = ptr + 16;
    editor::PackedFrame ownerLocal{}, ownerPivot{};
    for (u32 k = 0; k < 12; ++k) { ownerLocal[k] = rdF64(cur); cur += 8; }
    for (u32 k = 0; k < 12; ++k) { ownerPivot[k] = rdF64(cur); cur += 8; }
    Vec3d originMm{};
    originMm.x = rdF64(cur); cur += 8;
    originMm.y = rdF64(cur); cur += 8;
    originMm.z = rdF64(cur); cur += 8;
    std::vector<editor::PackedFrame> children(childCount);
    for (u32 i = 0; i < childCount; ++i) {
        for (u32 k = 0; k < 12; ++k) { children[i][k] = rdF64(cur); cur += 8; }
    }
    editor::convert::LocalOriginBakeResult res{};
    const auto st = editor::convert::bakeLocalOriginFrame(ownerLocal, ownerPivot, originMm, children, res);
    std::vector<u8> out;
    out.reserve(16u + (st == editor::convert::Status::Ok ? (192u + static_cast<size_t>(childCount) * 96u) : 0u));
    wrU32(out, 0x4F4F4B42u); // 'BKOO'
    wrU32(out, static_cast<u32>(st));
    wrU32(out, st == editor::convert::Status::Ok ? childCount : 0u);
    wrU32(out, 0u);
    if (st == editor::convert::Status::Ok) {
        auto wrFrame = [&](const editor::PackedFrame& f) {
            const size_t base = out.size();
            out.resize(base + 96u);
            std::memcpy(out.data() + base, f.data(), 96u);
        };
        wrFrame(res.ownerLocalMm);
        wrFrame(res.ownerPivotMm);
        for (const auto& cf : res.childLocalsMm) wrFrame(cf);
    }
    return storeBytesResult(std::move(out));
}

// Caller-owned rows, root scratch and ordered writes, in a single span.
FRAME_WASM_EXPORT uint32_t frame_wasm_edit_hierarchy_v1(uint32_t op, editor::HierarchyRow* rows, uint32_t count) {
    using namespace frame::editor;
    static_assert(sizeof(HierarchyRow) == 20 && sizeof(HierarchyWrite) == 12);
    constexpr size_t stride = sizeof(HierarchyRow) + sizeof(uint32_t) + sizeof(HierarchyWrite);
    if (!rows || reinterpret_cast<uintptr_t>(rows) % alignof(HierarchyRow) ||
        count > (UINT32_MAX - sizeof(HierarchyWrite)) / stride ||
        !validInputBytes(rows, count * stride + sizeof(HierarchyWrite))) return 0;
    auto* roots = reinterpret_cast<uint32_t*>(rows + count);
    return editHierarchy(static_cast<HierarchyOp>(op), {rows, count}, {roots, count},
                         {reinterpret_cast<HierarchyWrite*>(roots + count), count + 1});
}

// The existing planner writes remain in their original span. The adapter
// appends one aligned pose for each input row and the pending group.
FRAME_WASM_EXPORT uint32_t frame_wasm_place_hierarchy_v1(editor::HierarchyRow* rows, uint32_t count, uint32_t written) {
    using namespace frame::editor;
    static_assert(sizeof(HierarchyPose) == 104 && alignof(HierarchyPose) == 8);
    constexpr uint64_t stride = sizeof(HierarchyRow) + sizeof(uint32_t) + sizeof(HierarchyWrite);
    const uint64_t offset = (count * stride + sizeof(HierarchyWrite) + 7) & ~uint64_t{7};
    const uint64_t bytes = offset + (uint64_t{count} + 1) * sizeof(HierarchyPose);
    if (!rows || !count || !written || bytes > UINT32_MAX || written > count + 1 ||
        reinterpret_cast<uintptr_t>(rows) % alignof(HierarchyPose) ||
        !validInputBytes(rows, static_cast<uint32_t>(bytes))) return 0;
    const auto* writes = reinterpret_cast<const HierarchyWrite*>(reinterpret_cast<const uint32_t*>(rows + count) + count);
    auto* poses = reinterpret_cast<HierarchyPose*>(reinterpret_cast<uint8_t*>(rows) + offset);
    return placeHierarchy({rows, count}, {writes, written}, {poses, count + 1});
}

// =============================================================================
// Fused HASH v1 Codec & RFC 1952 Gzip Accelerators (shared with Web FrameHash)
// =============================================================================

namespace {


bool decodePrediction(std::span<const u8> encoded, uint32_t type, uint32_t flags,
                      uint32_t maxExclusive, std::vector<u8>& out, int64_t* maximum, std::string& error) {
    if (type > UINT16_MAX) return false;
    hash::PredictionChecks checks;
    checks.finite = (flags & 1u) != 0;
    if (flags & 4u) checks.maxExclusive = maxExclusive;
    i64 high = -1;
    if ((flags & 2u) && maximum) checks.maximum = &high;
    if (!hash::restorePredict(encoded, static_cast<hash::RecordType>(type), out, &error, checks)) {
        if (error == "Non-finite Float32 in HASH geometry") error = "Invalid HASH geometry";
        return false;
    }
    if (checks.maximum) std::memcpy(maximum, &high, sizeof(high));
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_gzip_compress(const uint8_t* rawPtr, uint32_t rawLen) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen)) { setLastError("Invalid gzip input range"); return 0u; }
    std::vector<u8> out;
    if (!io::gzipCompress(std::span<const u8>(rawPtr, rawLen), out)) {
        setLastError("Gzip compression failed");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_gzip_decompress(const uint8_t* gzPtr, uint32_t gzLen, uint32_t maxDecoded) {
    setLastError("");
    if (!validInputBytes(gzPtr, gzLen)) { setLastError("Invalid gzip input range"); return 0u; }
    std::vector<u8> out;
    std::string err;
    if (!io::gzipDecompress(std::span<const u8>(gzPtr, gzLen), out, static_cast<u64>(maxDecoded), &err)) {
        setLastError(err.empty() ? "Gzip decompression failed" : err);
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_prepare_predict(const uint8_t* rawPtr, uint32_t rawLen, uint32_t recordType) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen)) { setLastError("Invalid HASH input range"); return 0u; }
    std::vector<u8> out;
    if (!hash::preparePredict(std::span<const u8>(rawPtr, rawLen), static_cast<hash::RecordType>(recordType), out)) {
        setLastError("Unsupported or invalid HASH prediction input");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_restore_predict(
    const uint8_t* encPtr, uint32_t encLen, uint32_t recordType,
    uint32_t valFlags, uint32_t maxExclusive, int64_t* outMaxPtr) {
    setLastError("");
    if (!validInputBytes(encPtr, encLen) || (outMaxPtr && !validInputBytes(outMaxPtr, sizeof(*outMaxPtr)))) {
        setLastError("Invalid HASH prediction buffer range"); return 0u;
    }
    std::vector<u8> out;
    std::string err;
    if (!decodePrediction(std::span<const u8>(encPtr, encLen), recordType, valFlags, maxExclusive, out, outMaxPtr, err)) {
        setLastError(err.empty() ? "HASH prediction restore failed" : err);
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// Fused HASH block decode: optional RFC1952 gunzip -> optional restorePredict -> finite/bounds/width checks.
// Returns bytesHandle on success, 0 on error (check frame_wasm_last_error_*).
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_decode_block(
    const uint8_t* packedPtr, uint32_t packedLen,
    uint32_t recordType, uint32_t encodingFlags,
    uint32_t maxDecoded, uint32_t valFlags,
    uint32_t maxExclusive, int64_t* outMaxPtr) {
    setLastError("");
    if (!validInputBytes(packedPtr, packedLen) || (outMaxPtr && !validInputBytes(outMaxPtr, sizeof(*outMaxPtr)))) {
        setLastError("Invalid HASH decode buffer range"); return 0u;
    }
    const uint32_t width = recordType <= 65535u ? hash::typeWidth(static_cast<hash::RecordType>(recordType)) : 0;
    if (width == 0u) {
        setLastError("Unsupported HASH record type");
        return 0u;
    }
    const bool isZip     = (encodingFlags & hash::kFlagZip) != 0u;
    const bool isPredict = (encodingFlags & hash::kFlagPredict) != 0u;
    const uint64_t gunzipLimit = maxDecoded > 0u
        ? (isPredict ? (static_cast<uint64_t>(maxDecoded) * 2ull + 64ull) : static_cast<uint64_t>(maxDecoded))
        : 0ull;

    std::vector<u8> inflated;
    std::span<const u8> stage(packedPtr, packedLen);
    if (isZip) {
        std::string err;
        if (!io::gzipDecompress(stage, inflated, gunzipLimit, &err)) {
            setLastError(err.empty() ? "HASH record exceeds decoded limit" : err);
            return 0u;
        }
        stage = inflated;
    }

    std::vector<u8> out;
    if (isPredict) {
        std::string err;
        if (maxDecoded > 0u && stage.size() >= sizeof(uint32_t)) {
            uint32_t values = 0;
            std::memcpy(&values, stage.data(), sizeof(values));
            if (static_cast<uint64_t>(values) * 4u > maxDecoded) {
                setLastError("HASH decoded record limit"); return 0u;
            }
        }
        if (!decodePrediction(stage, recordType, valFlags, maxExclusive, out, outMaxPtr, err)) {
            setLastError(err.empty() ? "HASH prediction restore failed" : err);
            return 0u;
        }
        if (maxDecoded > 0u && out.size() > maxDecoded) {
            setLastError("HASH decoded record limit");
            return 0u;
        }
        if ((out.size() % width) != 0u) {
            setLastError("Invalid HASH typed length");
            return 0u;
        }
        return storeBytesResult(std::move(out));
    }

    if (maxDecoded > 0u && stage.size() > maxDecoded) {
        setLastError("HASH decoded record limit");
        return 0u;
    }
    if ((stage.size() % width) != 0u) {
        setLastError("Invalid HASH typed length");
        return 0u;
    }

    if (isZip) {
        out = std::move(inflated);
    } else {
        out.assign(stage.begin(), stage.end());
    }

    const bool checkFinite = (valFlags & 1u) != 0u;
    const bool trackMax    = (valFlags & 2u) != 0u;
    const bool hasCap      = (valFlags & 4u) != 0u;
    if (checkFinite || trackMax || hasCap) {
        const size_t wc = out.size() / 4u;
        const uint32_t* words = reinterpret_cast<const uint32_t*>(out.data());
        uint32_t maxV = 0u;
        for (size_t i = 0; i < wc; ++i) {
            const uint32_t w = words[i];
            if (checkFinite && (w & 0x7F800000u) == 0x7F800000u) {
                setLastError("Invalid HASH geometry");
                return 0u;
            }
            if (trackMax && w > maxV) maxV = w;
            if (hasCap && w >= maxExclusive) {
                setLastError("Invalid HASH geometry");
                return 0u;
            }
        }
        if (trackMax && outMaxPtr) *outMaxPtr = wc ? static_cast<int64_t>(maxV) : -1;
    }
    return storeBytesResult(std::move(out));
}

// Fused HASH block encode: picks smallest among uncompressed, gzip(raw), and gzip(preparePredict(raw)).
// Writes winning encoding flags (0, ZIP=256, or ZIP|PREDICT=768) into *outFlagsPtr.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_encode_block(
    const uint8_t* rawPtr, uint32_t rawLen, uint32_t recordType, uint32_t* outFlagsPtr) {
    setLastError("");
    if (!validInputBytes(rawPtr, rawLen) || (outFlagsPtr && !validInputBytes(outFlagsPtr, sizeof(*outFlagsPtr)))) {
        setLastError("Invalid HASH encode buffer range"); return 0u;
    }
    std::span<const u8> raw(rawPtr, rawLen);
    if (recordType > 65535u || !hash::typeWidth(static_cast<hash::RecordType>(recordType))) {
        setLastError("Unsupported HASH record type"); return 0u;
    }
    std::vector<u8> bestBytes;
    const u16 flags = hash::encodeHashBlock(static_cast<hash::RecordType>(recordType), raw, bestBytes);
    if (!flags) bestBytes.assign(raw.begin(), raw.end());
    if (outFlagsPtr) *outFlagsPtr = flags;
    return storeBytesResult(std::move(bestBytes));
}

// ============================================================================
// Stage U4m: Unified Component Selection & Viewport/Gizmo Selection FSM ABI
// ============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_comp_validate_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (!data || bytes < 40u || !validInputBytes(data, bytes)) {
        setLastError("Invalid component selection packet");
        return 0u;
    }
    auto readU32 = [&](size_t& cur, u32& out) -> bool {
        if (cur > bytes || bytes - cur < 4u) return false;
        std::memcpy(&out, data + cur, 4u);
        cur += 4u;
        return true;
    };
    auto appendU32 = [](std::vector<u8>& buf, u32 v) {
        const size_t at = buf.size();
        buf.resize(at + 4u);
        std::memcpy(buf.data() + at, &v, 4u);
    };

    size_t cur = 0u;
    u32 magic = 0, modeRaw = 0, kindRaw = 0, ownerCount = 0, hasComp = 0;
    u32 reqCount = 0, vCount = 0, sCount = 0, fhCount = 0, cellCount = 0;
    if (!readU32(cur, magic) || !readU32(cur, modeRaw) || !readU32(cur, kindRaw) ||
        !readU32(cur, ownerCount) || !readU32(cur, hasComp) || !readU32(cur, reqCount) ||
        !readU32(cur, vCount) || !readU32(cur, sCount) || !readU32(cur, fhCount) || !readU32(cur, cellCount)) {
        setLastError("Invalid component selection packet");
        return 0u;
    }
    if (magic != 0x564C5343u || modeRaw > 3u || kindRaw > 3u || hasComp > 1u) {
        setLastError("Invalid component selection packet");
        return 0u;
    }
    const auto mode = static_cast<Mode>(modeRaw);
    const auto kind = static_cast<TargetKind>(kindRaw);
    const Status reqStatus = validateSelectRequest(mode, ownerCount, kind, hasComp != 0u, reqCount);
    if (reqStatus != Status::Ok) {
        std::vector<u8> out;
        out.reserve(12u);
        appendU32(out, static_cast<u32>(reqStatus));
        appendU32(out, 0u);
        appendU32(out, kInvalidU32);
        return storeBytesResult(std::move(out));
    }
    if (!hasComp || reqCount == 0u) {
        if (bytes != 40u) {
            setLastError("Invalid component selection packet");
            return 0u;
        }
        std::vector<u8> out;
        out.reserve(12u);
        appendU32(out, static_cast<u32>(Status::Ok));
        appendU32(out, 0u);
        appendU32(out, kInvalidU32);
        return storeBytesResult(std::move(out));
    }

    if (kind == TargetKind::Mesh) {
        u32 meshV = 0, meshT = 0;
        if (!readU32(cur, meshV) || !readU32(cur, meshT)) {
            setLastError("Invalid mesh selection packet");
            return 0u;
        }
        const u64 need = static_cast<u64>(reqCount) * sizeof(i64);
        if (need != static_cast<u64>(bytes - cur)) {
            setLastError("Invalid mesh selection packet");
            return 0u;
        }
        std::vector<i64> req(reqCount);
        std::memcpy(req.data(), data + cur, static_cast<size_t>(need));
        std::vector<u32> resolved;
        u32 badIdx = kInvalidU32;
        const Status st = validateMeshSelectionBatch(mode, meshV, meshT, req, resolved, &badIdx);
        std::vector<u8> out;
        out.reserve(12u + resolved.size() * 4u);
        appendU32(out, static_cast<u32>(st));
        appendU32(out, static_cast<u32>(resolved.size()));
        appendU32(out, badIdx);
        for (u32 idx : resolved) appendU32(out, idx);
        return storeBytesResult(std::move(out));
    }

    // Spline / SplinePatch packed topology + request strings
    if (static_cast<u64>(fhCount) * 4u > static_cast<u64>(bytes - cur)) {
        setLastError("Invalid spline selection packet");
        return 0u;
    }
    std::vector<u32> fhVerts(fhCount);
    if (fhCount) {
        std::memcpy(fhVerts.data(), data + cur, static_cast<size_t>(fhCount) * 4u);
        cur += static_cast<size_t>(fhCount) * 4u;
    }
    auto readStrings = [&](u32 count, std::vector<std::string_view>& dest) -> bool {
        // Each string needs at least its 4-byte length prefix
        if (static_cast<u64>(count) * 4u > static_cast<u64>(bytes - cur)) return false;
        dest.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            u32 len = 0;
            if (!readU32(cur, len) || static_cast<u64>(len) > static_cast<u64>(bytes - cur)) return false;
            dest.emplace_back(reinterpret_cast<const char*>(data + cur), len);
            cur += len;
        }
        return true;
    };
    std::vector<std::string_view> vIds, sIds, reqToks;
    if (!readStrings(vCount, vIds) || !readStrings(sCount, sIds) || !readStrings(reqCount, reqToks) || cur != bytes) {
        setLastError("Invalid spline selection packet");
        return 0u;
    }
    SplineCageTopologyView topo{};
    topo.vertexIds       = vIds;
    topo.segmentIds      = sIds;
    topo.freeHandleVerts = fhVerts;
    topo.cellCount       = cellCount;
    std::vector<ResolvedSplineComp> resolved;
    u32 badIdx = kInvalidU32;
    const Status st = validateSplineSelectionBatch(mode, topo, reqToks, resolved, &badIdx);
    std::vector<u8> out;
    out.reserve(12u + resolved.size() * 8u);
    appendU32(out, static_cast<u32>(st));
    appendU32(out, static_cast<u32>(resolved.size()));
    appendU32(out, badIdx);
    for (const auto& r : resolved) {
        appendU32(out, static_cast<u32>(r.kind));
        appendU32(out, r.index);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_comp_mode_switch_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (!data || bytes < 32u || (bytes % 4u) != 0u || !validInputBytes(data, bytes)) {
        setLastError("Invalid mode switch packet");
        return 0u;
    }
    auto readU32At = [&](size_t idx) -> u32 {
        u32 v = 0;
        std::memcpy(&v, data + idx * 4u, 4u);
        return v;
    };
    const u32 prevModeRaw = readU32At(0);
    const u32 nextModeRaw = readU32At(1);
    const u32 prevScopeRaw = readU32At(2);
    const u32 targetKindRaw = readU32At(3);
    const u32 inFlags     = readU32At(4);
    const u32 vCount      = readU32At(5);
    const u32 sCount      = readU32At(6);
    const u32 selCount    = readU32At(7);
    if (prevModeRaw > 3u || nextModeRaw > 3u || prevScopeRaw > 1u || targetKindRaw > 3u || (inFlags & ~7u) != 0u) {
        setLastError("Invalid mode switch packet");
        return 0u;
    }

    ModeSwitchInput in{};
    in.prevMode     = static_cast<Mode>(prevModeRaw);
    in.nextMode     = static_cast<Mode>(nextModeRaw);
    in.prevScope    = static_cast<Scope>(prevScopeRaw);
    in.targetKind   = static_cast<TargetKind>(targetKindRaw);
    in.hasOwner     = (inFlags & 1u) != 0u;
    in.hasMeshBits  = (inFlags & 2u) != 0u;
    in.hasSplineSel = (inFlags & 4u) != 0u;

    const ModeSwitchPlan plan = planModeSwitch(in);
    std::vector<u32> verts;
    const size_t tailBytes = bytes - 32u;

    if (sCount > 0u) {
        const u64 need = (static_cast<u64>(sCount) * 2u + static_cast<u64>(selCount)) * 4u;
        if (need != tailBytes) {
            setLastError("Invalid spline edge payload");
            return 0u;
        }
        if (plan.convertSplineEdgeToVerts && selCount > 0u) {
            std::vector<u32> segA(sCount), segB(sCount), sel(selCount);
            const u8* p = data + 32u;
            std::memcpy(segA.data(), p, static_cast<size_t>(sCount) * 4u); p += static_cast<size_t>(sCount) * 4u;
            std::memcpy(segB.data(), p, static_cast<size_t>(sCount) * 4u); p += static_cast<size_t>(sCount) * 4u;
            std::memcpy(sel.data(), p, static_cast<size_t>(selCount) * 4u);
            convertSplineSegmentsToVertices(sel, segA, segB, vCount, verts);
        }
    } else if (selCount > 0u) {
        const u64 need = static_cast<u64>(selCount) * 8u;
        if (need != tailBytes) {
            setLastError("Invalid mesh edge payload");
            return 0u;
        }
        if (plan.convertMeshEdgeToVerts) {
            std::vector<EdgePair> edges(selCount);
            const u8* p = data + 32u;
            for (u32 i = 0; i < selCount; ++i) {
                std::memcpy(&edges[i].a, p + static_cast<size_t>(i) * 8u, 4u);
                std::memcpy(&edges[i].b, p + static_cast<size_t>(i) * 8u + 4u, 4u);
            }
            convertEdgePairsToVertices(edges, verts);
        }
    } else if (tailBytes != 0u) {
        setLastError("Unexpected mode switch trailing bytes");
        return 0u;
    }

    const u32 planFlags =
        (plan.preserveOwner ? 1u : 0u) |
        (plan.convertMeshEdgeToVerts ? 2u : 0u) |
        (plan.convertSplineEdgeToVerts ? 4u : 0u) |
        (plan.clearMeshSelection ? 8u : 0u) |
        (plan.clearSplineSelection ? 16u : 0u) |
        (plan.clearTempPivotAndHover ? 32u : 0u) |
        (plan.cancelPolygonTools ? 64u : 0u) |
        (plan.flashObjectBounds ? 128u : 0u);

    std::vector<u8> out(16u + verts.size() * 4u);
    auto writeU32 = [&](size_t idx, u32 v) { std::memcpy(out.data() + idx * 4u, &v, 4u); };
    writeU32(0, static_cast<u32>(plan.nextMode));
    writeU32(1, static_cast<u32>(plan.nextScope));
    writeU32(2, planFlags);
    writeU32(3, static_cast<u32>(verts.size()));
    if (!verts.empty()) std::memcpy(out.data() + 16u, verts.data(), verts.size() * 4u);
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_comp_set_op_v1(u32 op, u32 action, const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (bytes && (!data || !validInputBytes(data, bytes))) {
        setLastError("Invalid component set op buffer");
        return 0u;
    }
    auto readU32 = [&](size_t& cur, u32& v) -> bool {
        if (cur > bytes || bytes - cur < 4u) return false;
        std::memcpy(&v, data + cur, 4u);
        cur += 4u;
        return true;
    };
    auto appendU32 = [](std::vector<u8>& buf, u32 v) {
        const size_t at = buf.size();
        buf.resize(at + 4u);
        std::memcpy(buf.data() + at, &v, 4u);
    };

    if (action == 0u) {
        // Merge ordered dense u32 indices
        if (op > 2u || bytes < 8u || (bytes % 4u) != 0u) { setLastError("Invalid merge packet"); return 0u; }
        size_t cur = 0;
        u32 curCount = 0, hitCount = 0;
        if (!readU32(cur, curCount) || !readU32(cur, hitCount)) return 0u;
        const u64 need = (static_cast<u64>(curCount) + static_cast<u64>(hitCount)) * 4u;
        if (need != static_cast<u64>(bytes - cur)) { setLastError("Invalid merge packet"); return 0u; }
        std::vector<u32> state(curCount), hits(hitCount);
        if (curCount) { std::memcpy(state.data(), data + cur, static_cast<size_t>(curCount) * 4u); cur += static_cast<size_t>(curCount) * 4u; }
        if (hitCount) { std::memcpy(hits.data(), data + cur, static_cast<size_t>(hitCount) * 4u); }
        mergeOrderedIndices(state, hits, static_cast<SetOp>(op));
        std::vector<u8> out;
        out.reserve(4u + state.size() * 4u);
        appendU32(out, static_cast<u32>(state.size()));
        for (u32 v : state) appendU32(out, v);
        return storeBytesResult(std::move(out));
    }

    if (action == 1u) {
        // Invert selection in [0..universeCount)
        if (op > 3u || bytes < 8u || (bytes % 4u) != 0u) { setLastError("Invalid invert packet"); return 0u; }
        size_t cur = 0;
        u32 universe = 0, curCount = 0;
        if (!readU32(cur, universe) || !readU32(cur, curCount)) return 0u;
        if (universe > (1u << 26)) { setLastError("Invert universe exceeds limit"); return 0u; }
        if (static_cast<u64>(curCount) * 4u != static_cast<u64>(bytes - cur)) { setLastError("Invalid invert packet"); return 0u; }
        std::vector<u32> current(curCount);
        if (curCount) std::memcpy(current.data(), data + cur, static_cast<size_t>(curCount) * 4u);
        std::vector<u32> inv;
        const bool applied = invertMeshSelection(static_cast<Mode>(op), universe, current, inv);
        std::vector<u8> out;
        out.reserve(8u + inv.size() * 4u);
        appendU32(out, applied ? 1u : 0u);
        appendU32(out, static_cast<u32>(inv.size()));
        for (u32 v : inv) appendU32(out, v);
        return storeBytesResult(std::move(out));
    }

    if (action == 2u) {
        // Spline connected BFS
        if (op > 3u || bytes < 20u || (bytes % 4u) != 0u) { setLastError("Invalid spline connected packet"); return 0u; }
        size_t cur = 0;
        u32 vCount = 0, sCount = 0, cellCount = 0, cellEdgeCount = 0, seedCount = 0;
        if (!readU32(cur, vCount) || !readU32(cur, sCount) || !readU32(cur, cellCount) ||
            !readU32(cur, cellEdgeCount) || !readU32(cur, seedCount)) return 0u;
        if (vCount > (1u << 26) || sCount > (1u << 26) || cellCount > (1u << 26)) {
            setLastError("Spline connected counts exceed limit");
            return 0u;
        }
        const u64 offsetWords = cellCount > 0u ? (static_cast<u64>(cellCount) + 1u) : 0u;
        const u64 needWords = static_cast<u64>(sCount) * 2u + offsetWords + static_cast<u64>(cellEdgeCount) + static_cast<u64>(seedCount);
        if (needWords * 4u != static_cast<u64>(bytes - cur)) { setLastError("Invalid spline connected packet"); return 0u; }
        std::vector<u32> segA(sCount), segB(sCount), cellOffsets(static_cast<size_t>(offsetWords)), cellEdges(cellEdgeCount), seeds(seedCount);
        if (sCount) { std::memcpy(segA.data(), data + cur, static_cast<size_t>(sCount) * 4u); cur += static_cast<size_t>(sCount) * 4u; }
        if (sCount) { std::memcpy(segB.data(), data + cur, static_cast<size_t>(sCount) * 4u); cur += static_cast<size_t>(sCount) * 4u; }
        if (offsetWords) { std::memcpy(cellOffsets.data(), data + cur, static_cast<size_t>(offsetWords) * 4u); cur += static_cast<size_t>(offsetWords) * 4u; }
        if (cellEdgeCount) { std::memcpy(cellEdges.data(), data + cur, static_cast<size_t>(cellEdgeCount) * 4u); cur += static_cast<size_t>(cellEdgeCount) * 4u; }
        if (seedCount) { std::memcpy(seeds.data(), data + cur, static_cast<size_t>(seedCount) * 4u); }
        SplineCageTopologyView topo{};
        topo.vertexCount     = vCount;
        topo.segmentCount    = sCount;
        topo.segA            = segA;
        topo.segB            = segB;
        topo.cellCount       = cellCount;
        topo.cellEdgeOffsets = cellOffsets;
        topo.cellEdges       = cellEdges;
        std::vector<u32> items;
        const bool found = traverseSplineConnected(static_cast<Mode>(op), topo, seeds, items);
        std::vector<u8> out;
        out.reserve(8u + items.size() * 4u);
        appendU32(out, found ? 1u : 0u);
        appendU32(out, static_cast<u32>(items.size()));
        for (u32 v : items) appendU32(out, v);
        return storeBytesResult(std::move(out));
    }

    if (action == 3u) {
        // Spline loop walk (op = seedSeg)
        if (bytes < 8u) { setLastError("Invalid spline loop packet"); return 0u; }
        size_t cur = 0;
        u32 vCount = 0, sCount = 0;
        if (!readU32(cur, vCount) || !readU32(cur, sCount)) return 0u;
        const u64 posBytes = static_cast<u64>(vCount) * 24u;
        const u64 hBytes   = static_cast<u64>(sCount) * 24u;
        const u64 endBytes = static_cast<u64>(sCount) * 4u;
        const u64 need     = posBytes + hBytes * 2u + endBytes * 2u;
        if (need != static_cast<u64>(bytes - cur)) { setLastError("Invalid spline loop packet"); return 0u; }
        std::vector<Vec3d> pos(vCount), ha(sCount), hb(sCount);
        std::vector<u32> segA(sCount), segB(sCount);
        if (vCount) { std::memcpy(pos.data(), data + cur, static_cast<size_t>(posBytes)); cur += static_cast<size_t>(posBytes); }
        if (sCount) { std::memcpy(ha.data(),  data + cur, static_cast<size_t>(hBytes));   cur += static_cast<size_t>(hBytes); }
        if (sCount) { std::memcpy(hb.data(),  data + cur, static_cast<size_t>(hBytes));   cur += static_cast<size_t>(hBytes); }
        if (sCount) { std::memcpy(segA.data(), data + cur, static_cast<size_t>(endBytes)); cur += static_cast<size_t>(endBytes); }
        if (sCount) { std::memcpy(segB.data(), data + cur, static_cast<size_t>(endBytes)); }
        std::vector<u32> outSegs, outVerts;
        const bool found = walkSplineLoop(vCount, segA, segB, pos, ha, hb, op, outSegs, outVerts);
        std::vector<u8> out;
        out.reserve(12u + (outSegs.size() + outVerts.size()) * 4u);
        appendU32(out, found ? 1u : 0u);
        appendU32(out, static_cast<u32>(outSegs.size()));
        appendU32(out, static_cast<u32>(outVerts.size()));
        for (u32 s : outSegs) appendU32(out, s);
        for (u32 v : outVerts) appendU32(out, v);
        return storeBytesResult(std::move(out));
    }

    if (action == 4u) {
        // Parse strict mesh edge key "a:b" (op = vertexCount)
        const std::string_view tok = bytes ? std::string_view(reinterpret_cast<const char*>(data), bytes) : std::string_view{};
        EdgePair pair{};
        const bool ok = parseMeshEdgeKey(tok, op, pair);
        std::vector<u8> out;
        out.reserve(12u);
        appendU32(out, ok ? 1u : 0u);
        appendU32(out, ok ? pair.a : kInvalidU32);
        appendU32(out, ok ? pair.b : kInvalidU32);
        return storeBytesResult(std::move(out));
    }

    if (action == 5u) {
        // Soft selection config update (op = nextEnabled 0|1)
        if (op > 1u || bytes != 24u) { setLastError("Invalid soft selection packet"); return 0u; }
        u32 hasRadius = 0, curEnabled = 0;
        f64 curRadius = 100.0, nextRadius = 100.0;
        std::memcpy(&hasRadius, data + 0u, 4u);
        std::memcpy(&curEnabled, data + 4u, 4u);
        std::memcpy(&curRadius, data + 8u, 8u);
        std::memcpy(&nextRadius, data + 16u, 8u);
        if (hasRadius > 1u || curEnabled > 1u) { setLastError("Invalid soft selection packet"); return 0u; }
        SoftSelectionConfig cfg{curEnabled != 0u, curRadius};
        const Status st = applySoftSelectionUpdate(cfg, op != 0u, hasRadius ? std::optional<f64>(nextRadius) : std::nullopt);
        std::vector<u8> out(16u);
        const u32 stU = static_cast<u32>(st);
        const u32 enU = cfg.enabled ? 1u : 0u;
        std::memcpy(out.data() + 0u, &stU, 4u);
        std::memcpy(out.data() + 4u, &enU, 4u);
        std::memcpy(out.data() + 8u, &cfg.radiusMm, 8u);
        return storeBytesResult(std::move(out));
    }

    setLastError("Unknown component set op action");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_viewport_sel_policy_v1(u32 queryKind, const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (!data || !validInputBytes(data, bytes)) {
        setLastError("Invalid viewport policy buffer");
        return kInvalidU32;
    }

    if (queryKind == 0u) {
        // Gizmo eligibility (16 bytes)
        if (bytes != 16u) { setLastError("Invalid gizmo eligibility packet"); return kInvalidU32; }
        u32 w0 = 0, w1 = 0, w2 = 0, w3 = 0;
        std::memcpy(&w0, data + 0u, 4u);
        std::memcpy(&w1, data + 4u, 4u);
        std::memcpy(&w2, data + 8u, 4u);
        std::memcpy(&w3, data + 12u, 4u);
        const u32 modeRaw  = w0 & 0xFFu;
        const u32 scopeRaw = (w0 >> 8u) & 0xFFu;
        const u32 opRaw    = (w0 >> 16u) & 0xFFu;
        if (modeRaw > 3u || scopeRaw > 1u || opRaw > 2u || w3 != 0u) {
            setLastError("Invalid gizmo eligibility fields");
            return kInvalidU32;
        }
        GizmoEligibilityInput in{};
        in.mode                  = static_cast<Mode>(modeRaw);
        in.scope                 = static_cast<Scope>(scopeRaw);
        in.lastGizmoOp           = static_cast<u8>(opRaw);
        in.pivotEdit             = (w1 & (1u << 0u)) != 0u;
        in.polygonToolActive     = (w1 & (1u << 1u)) != 0u;
        in.viewIsMainPersp       = (w1 & (1u << 2u)) != 0u;
        in.soleSelectedIsCam     = (w1 & (1u << 3u)) != 0u;
        in.hasBounds             = (w1 & (1u << 4u)) != 0u;
        in.boundsDegenerate      = (w1 & (1u << 5u)) != 0u;
        in.isMotionKey           = (w1 & (1u << 6u)) != 0u;
        in.isSpline              = (w1 & (1u << 7u)) != 0u;
        in.loneSplineHasTangents = (w1 & (1u << 8u)) != 0u;
        in.selectedControlCount  = w2;
        const GizmoEligibility g = evaluateGizmoEligibility(in);
        return (g.visible ? 1u : 0u) |
               (g.singleControl ? 2u : 0u) |
               (g.allowMove ? 4u : 0u) |
               (g.allowRotate ? 8u : 0u) |
               (g.allowScale ? 16u : 0u) |
               (static_cast<u32>(g.resolvedViewDragOp) << 8u);
    }

    if (queryKind == 1u) {
        // Pointer priority (8 bytes)
        if (bytes != 8u) { setLastError("Invalid pointer priority packet"); return kInvalidU32; }
        u32 modeRaw = 0, fl = 0;
        std::memcpy(&modeRaw, data + 0u, 4u);
        std::memcpy(&fl, data + 4u, 4u);
        if (modeRaw > 3u) { setLastError("Invalid pointer priority mode"); return kInvalidU32; }
        PointerPriorityInput in{};
        in.mode                  = static_cast<Mode>(modeRaw);
        in.isAltDown             = (fl & (1u << 0u)) != 0u;
        in.isCtrlOrMeta          = (fl & (1u << 1u)) != 0u;
        in.isShift               = (fl & (1u << 2u)) != 0u;
        in.toolActive            = (fl & (1u << 3u)) != 0u;
        in.isOrthoView           = (fl & (1u << 4u)) != 0u;
        in.hitGizmoScaleArm      = (fl & (1u << 5u)) != 0u;
        in.hitGizmoOther         = (fl & (1u << 6u)) != 0u;
        in.hitSceneHelper        = (fl & (1u << 7u)) != 0u;
        in.hitSplineHandle       = (fl & (1u << 8u)) != 0u;
        in.hitSplineVertex       = (fl & (1u << 9u)) != 0u;
        in.hitSplineSelected     = (fl & (1u << 10u)) != 0u;
        in.hitPolyVertexSelected = (fl & (1u << 11u)) != 0u;
        return static_cast<u32>(resolvePointerPriority(in));
    }

    if (queryKind == 2u) {
        // Click-stack & component miss (40 bytes)
        if (bytes != 40u) { setLastError("Invalid click/miss policy packet"); return kInvalidU32; }
        f64 xy[4]{};
        u32 fl = 0, mo = 0;
        std::memcpy(xy, data + 0u, 32u);
        std::memcpy(&fl, data + 32u, 4u);
        std::memcpy(&mo, data + 36u, 4u);
        const u32 modeRaw = mo & 0xFFu;
        const u32 opRaw   = (mo >> 8u) & 0xFFu;
        if (modeRaw > 3u || opRaw > 2u) { setLastError("Invalid click/miss fields"); return kInvalidU32; }
        ClickStackQuery q{};
        q.x               = xy[0];
        q.y               = xy[1];
        q.prevX           = xy[2];
        q.prevY           = xy[3];
        q.hasPrev         = (fl & (1u << 0u)) != 0u;
        q.cameraSame      = (fl & (1u << 1u)) != 0u;
        q.sceneSame       = (fl & (1u << 2u)) != 0u;
        q.selectionSame   = (fl & (1u << 3u)) != 0u;
        q.objectMode      = (fl & (1u << 4u)) != 0u;
        q.isReplaceOp     = (fl & (1u << 5u)) != 0u;
        q.prevTransparent = (fl & (1u << 6u)) != 0u;
        q.linesOnly       = (fl & (1u << 7u)) != 0u;
        const bool advance = shouldAdvanceClickStack(q);
        const auto miss = resolveComponentMiss(
            static_cast<Mode>(modeRaw), static_cast<SetOp>(opRaw),
            (fl & (1u << 8u)) != 0u, (fl & (1u << 9u)) != 0u, (fl & (1u << 10u)) != 0u);
        return (advance ? 1u : 0u) | (static_cast<u32>(miss) << 8u);
    }

    if (queryKind == 3u) {
        // Validate selection rect (64 bytes = 8 f64s)
        if (bytes != 64u) { setLastError("Invalid rect validation packet"); return kInvalidU32; }
        f64 v[8]{};
        std::memcpy(v, data, 64u);
        return static_cast<u32>(validateSelectionRect(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]));
    }

    setLastError("Unknown viewport policy query");
    return kInvalidU32;
}

// =============================================================================
// U5a: Portable Material Validation, Patch Tags/Surfaces, Shelf, Appearance,
//      UV Planning & Normal-Map Settings (Zero-JSON Binary ABI)
// =============================================================================

namespace {

inline bool readU32Packet(const uint8_t* p, size_t total, size_t& off, uint32_t& out) noexcept {
    if (total < off || total - off < 4u) return false;
    std::memcpy(&out, p + off, 4u);
    off += 4u;
    return true;
}

inline bool readI64Packet(const uint8_t* p, size_t total, size_t& off, int64_t& out) noexcept {
    if (total < off || total - off < 8u) return false;
    std::memcpy(&out, p + off, 8u);
    off += 8u;
    return true;
}

inline bool readF64Packet(const uint8_t* p, size_t total, size_t& off, double& out) noexcept {
    if (total < off || total - off < 8u) return false;
    std::memcpy(&out, p + off, 8u);
    off += 8u;
    return true;
}

inline bool readStrViewPacket(const uint8_t* p, size_t total, size_t& off, std::string_view& out) noexcept {
    uint32_t len = 0u;
    if (!readU32Packet(p, total, off, len) || len > total - off) return false;
    out = std::string_view(reinterpret_cast<const char*>(p + off), len);
    off += len;
    return true;
}

inline void appendU32Le(std::vector<uint8_t>& out, uint32_t v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}

inline void appendF64Le(std::vector<uint8_t>& out, double v) {
    const size_t at = out.size();
    out.resize(at + 8u);
    std::memcpy(out.data() + at, &v, 8u);
}

inline void appendF32Le(std::vector<uint8_t>& out, float v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}

inline void appendStrPacket(std::vector<uint8_t>& out, std::string_view s) {
    appendU32Le(out, static_cast<uint32_t>(s.size()));
    if (!s.empty()) {
        const auto* b = reinterpret_cast<const uint8_t*>(s.data());
        out.insert(out.end(), b, b + s.size());
    }
}

constexpr uint32_t kU5aMaxItems = 1u << 22;

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_material_validate_v1(uint32_t op, const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (!validInputBytes(data, bytes)) { setLastError("Invalid material validate buffer"); return 0u; }

    std::vector<uint8_t> out;
    if (op == 0u) {
        // numericOptions(keyUtf8) -> 40 bytes
        const std::string_view key = bytes ? std::string_view(reinterpret_cast<const char*>(data), bytes) : std::string_view{};
        const NumericOptions opt = numericOptions(key);
        out.reserve(40u);
        appendU32Le(out, opt.valid ? 1u : 0u);
        appendU32Le(out, opt.prec);
        appendU32Le(out, opt.hasStepFixed ? 1u : 0u);
        appendU32Le(out, 0u);
        appendF64Le(out, opt.min);
        appendF64Le(out, opt.max);
        appendF64Le(out, opt.minStep);
        appendF64Le(out, opt.stepFixed);
        return storeBytesResult(std::move(out));
    }
    if (op == 1u) {
        // validateCreate: flags(u32), existingCount(u32), nameLen(u32), paramCount(u32), nameBytes, params...
        size_t off = 0u;
        uint32_t flags = 0u, existingCount = 0u, nameLen = 0u, paramCount = 0u;
        if (!readU32Packet(data, bytes, off, flags) ||
            !readU32Packet(data, bytes, off, existingCount) ||
            !readU32Packet(data, bytes, off, nameLen) ||
            !readU32Packet(data, bytes, off, paramCount) ||
            nameLen > bytes - off || paramCount > 256u) {
            setLastError("Malformed material.create packet");
            return 0u;
        }
        std::optional<std::string_view> rawName;
        if (flags & 1u) rawName = std::string_view(reinterpret_cast<const char*>(data + off), nameLen);
        off += nameLen;
        hash::FrameValue paramsVal = hash::FrameValue::makeObject();
        const bool hasParams = (flags & 4u) != 0u;
        for (uint32_t i = 0u; i < paramCount; ++i) {
            std::string_view k;
            if (!readStrViewPacket(data, bytes, off, k) || bytes - off < 9u) {
                setLastError("Malformed material.create param");
                return 0u;
            }
            const uint8_t kind = data[off++];
            double v = 0.0;
            std::memcpy(&v, data + off, 8u);
            off += 8u;
            if (kind == 0u) paramsVal.objectVal.emplace_back(std::string(k), hash::FrameValue::makeNumber(v));
            else paramsVal.objectVal.emplace_back(std::string(k), hash::FrameValue::makeString("invalid"));
        }
        MaterialRecord rec{};
        std::string err;
        const Status st = validateCreate(hasParams ? &paramsVal : nullptr, rawName, (flags & 2u) != 0u, existingCount, rec, err);
        const auto arr = rec.toParamsArray();
        out.reserve(16u + 160u + err.size() + rec.name.size());
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        appendU32Le(out, static_cast<uint32_t>(rec.name.size()));
        appendU32Le(out, 0u);
        for (double p : arr) appendF64Le(out, p);
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        if (!rec.name.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(rec.name.data()), reinterpret_cast<const uint8_t*>(rec.name.data()) + rec.name.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 2u) {
        // validateRename: isDefault(u32), nameLen(u32), nameBytes
        size_t off = 0u;
        uint32_t isDef = 0u, nameLen = 0u;
        if (!readU32Packet(data, bytes, off, isDef) || !readU32Packet(data, bytes, off, nameLen) || nameLen > bytes - off) {
            setLastError("Malformed material.rename packet");
            return 0u;
        }
        const std::string_view raw(reinterpret_cast<const char*>(data + off), nameLen);
        std::string trimmed, err;
        const Status st = validateRename(raw, isDef != 0u, trimmed, err);
        out.reserve(12u + err.size() + trimmed.size());
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        appendU32Le(out, static_cast<uint32_t>(trimmed.size()));
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        if (!trimmed.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(trimmed.data()), reinterpret_cast<const uint8_t*>(trimmed.data()) + trimmed.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 3u) {
        // planAndApplyTextureEdit: 13*u32 row + slot + imageToken + channel + flags + sourceCount = 72 bytes
        if (bytes != 72u) { setLastError("Invalid texture edit packet size"); return 0u; }
        uint32_t w[18]{};
        std::memcpy(w, data, 72u);
        MaterialRecord mat{};
        for (uint32_t i = 0u; i < kMapSlotCount; ++i) mat.mapAssets[i] = w[i];
        mat.opacityChannel = w[8];
        mat.roughChannel   = w[9];
        mat.metalChannel   = w[10];
        mat.aoChannel      = w[11];
        mat.alphaMode      = w[12];
        const uint32_t flags = w[16];
        mat.bump = (flags & 16u) ? 1.0 : 0.0;
        TextureEditRequest req{};
        req.slot        = w[13];
        req.imageToken  = w[14];
        req.channel     = w[15];
        req.packed      = (flags & 1u) != 0u;
        req.hasUv       = (flags & 2u) != 0u;
        req.load        = (flags & 4u) != 0u;
        req.alpha       = (flags & 8u) != 0u;
        req.isDefault   = (flags & 32u) != 0u;
        req.remove      = (flags & 64u) != 0u;
        req.numeric     = (flags & 128u) != 0u;
        req.hasChannel  = (flags & 256u) != 0u;
        req.sourceCount = w[17];
        bool changed = false, initBump = false;
        std::string err;
        const Status st = planAndApplyTextureEdit(mat, req, changed, initBump, err);
        out.reserve(68u + err.size());
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, changed ? 1u : 0u);
        appendU32Le(out, initBump ? 1u : 0u);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        for (uint32_t i = 0u; i < kMapSlotCount; ++i) appendU32Le(out, mat.mapAssets[i]);
        appendU32Le(out, mat.opacityChannel);
        appendU32Le(out, mat.roughChannel);
        appendU32Le(out, mat.metalChannel);
        appendU32Le(out, mat.aoChannel);
        appendU32Le(out, mat.alphaMode);
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 4u) {
        // parseTextureSlot (sub=0) or parseTextureChannel (sub=1)
        size_t off = 0u;
        uint32_t sub = 0u;
        std::string_view raw;
        if (!readU32Packet(data, bytes, off, sub) || !readStrViewPacket(data, bytes, off, raw)) {
            setLastError("Malformed slot/channel packet");
            return 0u;
        }
        uint32_t val = kInvalidU32;
        bool ok = false, isNum = false;
        if (sub == 0u) ok = parseTextureSlot(raw, val, isNum);
        else if (sub == 1u) ok = parseTextureChannel(raw, val);
        out.reserve(12u);
        appendU32Le(out, ok ? 1u : 0u);
        appendU32Le(out, val);
        appendU32Le(out, isNum ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown material validate op");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_material_tags_plan_v1(uint32_t op, const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (!validInputBytes(data, bytes)) { setLastError("Invalid material tags buffer"); return 0u; }
    size_t off = 0u;
    std::vector<uint8_t> out;

    auto readStrList = [&](std::vector<std::string_view>& dst) -> bool {
        uint32_t n = 0u;
        if (!readU32Packet(data, bytes, off, n) || n > kU5aMaxItems || (bytes - off) / 4u < n) return false;
        dst.resize(n);
        for (uint32_t i = 0u; i < n; ++i) if (!readStrViewPacket(data, bytes, off, dst[i])) return false;
        return true;
    };
    auto readU32List = [&](std::vector<uint32_t>& dst) -> bool {
        uint32_t n = 0u;
        if (!readU32Packet(data, bytes, off, n) || n > kU5aMaxItems || (bytes - off) / 4u < n) return false;
        dst.resize(n);
        if (n > 0u) { std::memcpy(dst.data(), data + off, static_cast<size_t>(n) * 4u); off += static_cast<size_t>(n) * 4u; }
        return true;
    };

    if (op == 0u) {
        // resolveTagCells
        std::vector<std::string_view> cellKeyViews;
        if (!readStrList(cellKeyViews)) { setLastError("Malformed cell keys"); return 0u; }
        std::vector<std::string> ownedKeys;
        ownedKeys.reserve(cellKeyViews.size());
        for (auto sv : cellKeyViews) ownedKeys.emplace_back(sv);
        PatchCellIndex index(std::move(ownedKeys));

        uint32_t surfCount = 0u;
        if (!readU32Packet(data, bytes, off, surfCount) || surfCount > kU5aMaxItems || (bytes - off) / 12u < surfCount) { setLastError("Malformed surfaces"); return 0u; }
        std::vector<std::vector<uint32_t>> surfCells(surfCount);
        std::vector<std::vector<std::string_view>> surfKeys(surfCount);
        std::vector<NamedSurfaceSpec> surfs(surfCount);
        for (uint32_t i = 0u; i < surfCount; ++i) {
            std::string_view sName;
            if (!readStrViewPacket(data, bytes, off, sName) || !readU32List(surfCells[i]) || !readStrList(surfKeys[i])) {
                setLastError("Malformed surface entry");
                return 0u;
            }
            surfs[i] = {sName, surfCells[i], surfKeys[i]};
        }
        std::string_view tagSurf;
        std::vector<std::string_view> tagSurfs, tagKeys;
        std::vector<uint32_t> tagCells;
        if (!readStrViewPacket(data, bytes, off, tagSurf) || !readStrList(tagSurfs) ||
            !readU32List(tagCells) || !readStrList(tagKeys)) {
            setLastError("Malformed tag cell spec");
            return 0u;
        }
        ResolvedTagCells res;
        resolveTagCells(index, surfs, tagSurf, tagSurfs, tagCells, tagKeys, res);
        appendU32Le(out, static_cast<uint32_t>(res.cellIndices.size()));
        for (u32 ci : res.cellIndices) appendU32Le(out, ci);
        appendU32Le(out, static_cast<uint32_t>(res.missingSurfaces.size()));
        for (const auto& s : res.missingSurfaces) appendStrPacket(out, s);
        appendU32Le(out, static_cast<uint32_t>(res.missingKeys.size()));
        for (const auto& s : res.missingKeys) appendStrPacket(out, s);
        appendU32Le(out, static_cast<uint32_t>(res.outOfRangeCells.size()));
        for (u32 ci : res.outOfRangeCells) appendU32Le(out, ci);
        return storeBytesResult(std::move(out));
    }
    if (op == 1u) {
        // resolveCellsArgument
        std::vector<std::string_view> cellKeyViews;
        if (!readStrList(cellKeyViews)) { setLastError("Malformed cell keys"); return 0u; }
        std::vector<std::string> ownedKeys;
        ownedKeys.reserve(cellKeyViews.size());
        for (auto sv : cellKeyViews) ownedKeys.emplace_back(sv);
        PatchCellIndex index(std::move(ownedKeys));

        uint32_t itemCount = 0u;
        if (!readU32Packet(data, bytes, off, itemCount) || itemCount > kU5aMaxItems || (bytes - off) / 5u < itemCount) { setLastError("Malformed cell arg items"); return 0u; }
        std::vector<CellArgItem> items(itemCount);
        for (uint32_t i = 0u; i < itemCount; ++i) {
            if (off >= bytes) { setLastError("Truncated cell arg item"); return 0u; }
            const uint8_t isStr = data[off++];
            items[i].isString = (isStr != 0u);
            if (items[i].isString) {
                if (!readStrViewPacket(data, bytes, off, items[i].strVal)) { setLastError("Truncated cell key item"); return 0u; }
            } else {
                if (!readI64Packet(data, bytes, off, items[i].intVal)) { setLastError("Truncated cell index item"); return 0u; }
            }
        }
        std::vector<u32> cells;
        std::vector<std::string> keys;
        std::string err;
        const Status st = resolveCellsArgument(index, items, cells, keys, err);
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        appendU32Le(out, static_cast<uint32_t>(cells.size()));
        appendU32Le(out, static_cast<uint32_t>(keys.size()));
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        for (u32 ci : cells) appendU32Le(out, ci);
        for (const auto& k : keys) appendStrPacket(out, k);
        return storeBytesResult(std::move(out));
    }
    if (op == 2u) {
        // validateNamedSurfaceName
        const std::string_view name = bytes ? std::string_view(reinterpret_cast<const char*>(data), bytes) : std::string_view{};
        std::string err;
        const bool ok = validateNamedSurfaceName(name, err);
        appendU32Le(out, ok ? 1u : 0u);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 3u) {
        // diagnoseMaterials
        uint32_t objCount = 0u;
        if (!readU32Packet(data, bytes, off, objCount) || objCount > kU5aMaxItems || (bytes - off) / 28u < objCount) { setLastError("Malformed diag objects"); return 0u; }
        struct ObjHold {
            std::string_view hash, name;
            bool hasMesh = false;
            u32 triCount = 0u;
            PatchCellIndex index;
            std::vector<std::vector<u32>> surfCells;
            std::vector<std::vector<std::string_view>> surfKeys;
            std::vector<NamedSurfaceSpec> surfs;
            std::vector<std::vector<std::string_view>> tagSurfs, tagKeys;
            std::vector<std::vector<u32>> tagCells;
            std::vector<DiagnosticTagInput> tags;
        };
        std::vector<ObjHold> holds(objCount);
        for (uint32_t oi = 0u; oi < objCount; ++oi) {
            auto& h = holds[oi];
            uint32_t hasMesh = 0u, triCount = 0u;
            std::vector<std::string_view> cellKeyViews;
            if (!readStrViewPacket(data, bytes, off, h.hash) ||
                !readStrViewPacket(data, bytes, off, h.name) ||
                !readU32Packet(data, bytes, off, hasMesh) ||
                !readU32Packet(data, bytes, off, triCount) ||
                !readStrList(cellKeyViews)) {
                setLastError("Malformed diag object header");
                return 0u;
            }
            h.hasMesh = (hasMesh != 0u);
            h.triCount = triCount;
            std::vector<std::string> ownedKeys;
            ownedKeys.reserve(cellKeyViews.size());
            for (auto sv : cellKeyViews) ownedKeys.emplace_back(sv);
            h.index = PatchCellIndex(std::move(ownedKeys));

            uint32_t surfCount = 0u;
            if (!readU32Packet(data, bytes, off, surfCount) || surfCount > kU5aMaxItems || (bytes - off) / 12u < surfCount) { setLastError("Malformed diag surfaces"); return 0u; }
            h.surfCells.resize(surfCount);
            h.surfKeys.resize(surfCount);
            h.surfs.resize(surfCount);
            for (uint32_t si = 0u; si < surfCount; ++si) {
                std::string_view sName;
                if (!readStrViewPacket(data, bytes, off, sName) || !readU32List(h.surfCells[si]) || !readStrList(h.surfKeys[si])) {
                    setLastError("Malformed diag surface");
                    return 0u;
                }
                h.surfs[si] = {sName, h.surfCells[si], h.surfKeys[si]};
            }
            uint32_t tagCount = 0u;
            if (!readU32Packet(data, bytes, off, tagCount) || tagCount > kU5aMaxItems || (bytes - off) / 32u < tagCount) { setLastError("Malformed diag tags"); return 0u; }
            h.tagSurfs.resize(tagCount);
            h.tagKeys.resize(tagCount);
            h.tagCells.resize(tagCount);
            h.tags.resize(tagCount);
            for (uint32_t ti = 0u; ti < tagCount; ++ti) {
                std::string_view tUid, sName;
                uint32_t tFlags = 0u, maskBytes = 0u, maskTris = 0u;
                if (!readStrViewPacket(data, bytes, off, tUid) ||
                    !readU32Packet(data, bytes, off, tFlags) ||
                    !readU32Packet(data, bytes, off, maskBytes) ||
                    !readU32Packet(data, bytes, off, maskTris) ||
                    !readStrViewPacket(data, bytes, off, sName) ||
                    !readStrList(h.tagSurfs[ti]) ||
                    !readU32List(h.tagCells[ti]) ||
                    !readStrList(h.tagKeys[ti])) {
                    setLastError("Malformed diag tag");
                    return 0u;
                }
                DiagnosticTagInput dt{};
                dt.tagUid             = tUid;
                dt.validMaterial      = (tFlags & 1u) != 0u;
                dt.hasPersistentCells = (tFlags & 2u) != 0u;
                dt.hasFaceMask        = (tFlags & 4u) != 0u;
                dt.stalePatch         = (tFlags & 8u) != 0u;
                dt.anyFaceOob         = (tFlags & 16u) != 0u;
                dt.maskActualBytes    = maskBytes;
                dt.maskTriangleCount  = maskTris;
                dt.surfaceName        = sName;
                dt.surfaceNames       = h.tagSurfs[ti];
                dt.cellIndices        = h.tagCells[ti];
                dt.cellKeys           = h.tagKeys[ti];
                h.tags[ti]            = dt;
            }
        }
        std::vector<DiagnosticObjectInput> inputs;
        inputs.reserve(objCount);
        for (const auto& h : holds) {
            inputs.push_back({h.hash, h.name, h.hasMesh, h.triCount, &h.index, h.surfs, h.tags});
        }
        const DiagnosticReport rep = diagnoseMaterials(inputs);
        appendU32Le(out, rep.ok ? 1u : 0u);
        appendU32Le(out, rep.checkedObjects);
        appendU32Le(out, rep.checkedTags);
        appendU32Le(out, rep.checkedSurfaces);
        appendU32Le(out, static_cast<uint32_t>(rep.warnings.size()));
        for (const auto& w : rep.warnings) {
            appendStrPacket(out, w.entityHash);
            appendStrPacket(out, w.entityName);
            appendStrPacket(out, w.kind);
            appendStrPacket(out, w.tagUid);
            appendStrPacket(out, w.surface);
            appendStrPacket(out, w.message);
            appendU32Le(out, static_cast<uint32_t>(w.missingKeys.size()));
            for (const auto& k : w.missingKeys) appendStrPacket(out, k);
            appendU32Le(out, static_cast<uint32_t>(w.outOfRangeCells.size()));
            for (u32 c : w.outOfRangeCells) appendU32Le(out, c);
        }
        return storeBytesResult(std::move(out));
    }
    if (op == 4u) {
        // canonicalPatchCellKey batch
        uint32_t cellCount = 0u;
        if (!readU32Packet(data, bytes, off, cellCount) || cellCount > kU5aMaxItems) { setLastError("Malformed canonical key batch"); return 0u; }
        appendU32Le(out, cellCount);
        std::vector<std::string_view> edges;
        for (uint32_t ci = 0u; ci < cellCount; ++ci) {
            if (!readStrList(edges)) { setLastError("Malformed edge list"); return 0u; }
            appendStrPacket(out, canonicalPatchCellKey(edges));
        }
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown material tags op");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_material_shelf_plan_v1(uint32_t op, const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (!validInputBytes(data, bytes)) { setLastError("Invalid material shelf buffer"); return 0u; }
    size_t off = 0u;
    std::vector<uint8_t> out;

    if (op == 0u) {
        // planMaterialAliases: u32 count, u32 pad, ShelfAliasRow rows[count]
        uint32_t count = 0u, pad = 0u;
        if (!readU32Packet(data, bytes, off, count) || !readU32Packet(data, bytes, off, pad) ||
            count > kU5aMaxItems || (bytes - off) / sizeof(ShelfAliasRow) < count) {
            setLastError("Malformed material alias table");
            return 0u;
        }
        std::vector<ShelfAliasRow> rows(count);
        if (count > 0u) std::memcpy(rows.data(), data + off, static_cast<size_t>(count) * sizeof(ShelfAliasRow));
        planMaterialAliases(rows);
        out.reserve(4u + static_cast<size_t>(count) * 4u);
        appendU32Le(out, count);
        for (const auto& r : rows) appendU32Le(out, r.alias);
        return storeBytesResult(std::move(out));
    }
    if (op == 1u) {
        // shouldAutoSplitMaterial (16 bytes)
        if (bytes != 16u) { setLastError("Invalid auto-split packet"); return 0u; }
        uint32_t w[4]{};
        std::memcpy(w, data, 16u);
        AutoSplitInput in{};
        in.isDefault      = (w[0] & 1u) != 0u;
        in.ongoingEdit    = (w[0] & 2u) != 0u;
        in.inBatch        = (w[0] & 4u) != 0u;
        in.hasTargetOwner = (w[0] & 8u) != 0u;
        in.hasTargetTag   = (w[0] & 16u) != 0u;
        in.userCount      = w[1];
        in.targetCount    = w[2];
        appendU32Le(out, shouldAutoSplitMaterial(in) ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    if (op == 2u) {
        // planMaterialCleanup: u32 count, u32 defaultIdx, u8 isUsed[count] padded to 8B, ShelfAliasRow rows[count]
        uint32_t count = 0u, defaultIdx = 0u;
        if (!readU32Packet(data, bytes, off, count) || !readU32Packet(data, bytes, off, defaultIdx) || count > kU5aMaxItems) {
            setLastError("Malformed cleanup header");
            return 0u;
        }
        const size_t usedBytes = (static_cast<size_t>(count) + 7u) & ~size_t(7u);
        if (usedBytes > bytes - off || (bytes - off - usedBytes) / sizeof(ShelfAliasRow) < count) {
            setLastError("Truncated cleanup payload");
            return 0u;
        }
        const std::span<const u8> isUsed(data + off, count);
        off += usedBytes;
        std::vector<ShelfAliasRow> rows(count);
        if (count > 0u) std::memcpy(rows.data(), data + off, static_cast<size_t>(count) * sizeof(ShelfAliasRow));
        CleanupPlan plan;
        planMaterialCleanup(rows, defaultIdx, isUsed, plan);
        out.reserve(4u + static_cast<size_t>(count) * 5u);
        appendU32Le(out, count);
        for (u32 r : plan.remap) appendU32Le(out, r);
        out.insert(out.end(), plan.toDelete.begin(), plan.toDelete.end());
        return storeBytesResult(std::move(out));
    }
    if (op == 3u) {
        // resolveEffectiveMaterialChains: u32 count, count * {u32 parentIdx, u32 replicaSourceIdx, u32 flags}
        uint32_t count = 0u;
        if (!readU32Packet(data, bytes, off, count) || count > kU5aMaxItems || (bytes - off) / 12u < count) {
            setLastError("Malformed effective material chain packet");
            return 0u;
        }
        std::vector<EffectiveOwnerRow> rows(count);
        for (uint32_t i = 0u; i < count; ++i) {
            uint32_t w[3]{};
            std::memcpy(w, data + off, 12u);
            off += 12u;
            rows[i].parentIdx        = w[0];
            rows[i].replicaSourceIdx = w[1];
            rows[i].hasOwnTags       = static_cast<u8>(w[2] & 1u);
            rows[i].hasUnmaskedTags  = static_cast<u8>((w[2] >> 1u) & 1u);
        }
        std::vector<EffectiveResolution> res;
        resolveEffectiveMaterialChains(rows, res);
        out.reserve(4u + static_cast<size_t>(count) * 8u);
        appendU32Le(out, count);
        for (const auto& r : res) {
            appendU32Le(out, static_cast<uint32_t>(r.kind));
            appendU32Le(out, r.sourceRow);
        }
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown material shelf op");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_appearance_report_v1(const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (bytes < 24u || !validInputBytes(data, bytes) || !data) { setLastError("Malformed appearance report header"); return 0u; }
    size_t off = 0u;
    uint32_t cornerCount = 0u, triCount = 0u, hasUv = 0u, reqCornerCount = 0u, reqFaceCount = 0u, tagCount = 0u;
    if (!readU32Packet(data, bytes, off, cornerCount) ||
        !readU32Packet(data, bytes, off, triCount) ||
        !readU32Packet(data, bytes, off, hasUv) ||
        !readU32Packet(data, bytes, off, reqCornerCount) ||
        !readU32Packet(data, bytes, off, reqFaceCount) ||
        !readU32Packet(data, bytes, off, tagCount) ||
        cornerCount > kU5aMaxItems || reqCornerCount > kU5aMaxItems || reqFaceCount > kU5aMaxItems || tagCount > 65536u) {
        setLastError("Invalid appearance report dimensions");
        return 0u;
    }
    std::vector<float> uvCopy;
    if (hasUv != 0u) {
        const size_t uvFloats = static_cast<size_t>(cornerCount) * 2u;
        if ((bytes - off) / 4u < uvFloats) { setLastError("Truncated UV buffer"); return 0u; }
        uvCopy.resize(uvFloats);
        if (uvFloats > 0u) { std::memcpy(uvCopy.data(), data + off, uvFloats * 4u); off += uvFloats * 4u; }
    }
    if ((bytes - off) / 4u < static_cast<size_t>(reqCornerCount) + reqFaceCount) {
        setLastError("Truncated appearance sample lists");
        return 0u;
    }
    std::vector<uint32_t> reqCorners(reqCornerCount), reqFaces(reqFaceCount);
    if (reqCornerCount > 0u) { std::memcpy(reqCorners.data(), data + off, static_cast<size_t>(reqCornerCount) * 4u); off += static_cast<size_t>(reqCornerCount) * 4u; }
    if (reqFaceCount > 0u) { std::memcpy(reqFaces.data(), data + off, static_cast<size_t>(reqFaceCount) * 4u); off += static_cast<size_t>(reqFaceCount) * 4u; }

    if ((bytes - off) / 16u < tagCount) { setLastError("Truncated appearance tags"); return 0u; }
    std::vector<std::vector<uint32_t>> tagWords(tagCount);
    std::vector<AppearanceTagInput> tagInputs(tagCount);
    for (uint32_t ti = 0u; ti < tagCount; ++ti) {
        std::string_view tUid, mUid;
        uint32_t hasMask = 0u, wordCount = 0u;
        if (!readStrViewPacket(data, bytes, off, tUid) ||
            !readStrViewPacket(data, bytes, off, mUid) ||
            !readU32Packet(data, bytes, off, hasMask) ||
            !readU32Packet(data, bytes, off, wordCount) ||
            wordCount > kU5aMaxItems || (bytes - off) / 4u < wordCount) {
            setLastError("Malformed appearance tag payload");
            return 0u;
        }
        tagWords[ti].resize(wordCount);
        if (wordCount > 0u) { std::memcpy(tagWords[ti].data(), data + off, static_cast<size_t>(wordCount) * 4u); off += static_cast<size_t>(wordCount) * 4u; }
        tagInputs[ti] = {tUid, mUid, hasMask != 0u, tagWords[ti]};
    }

    AppearanceReport rep;
    std::string err;
    const Status st = buildAppearanceReport(cornerCount, triCount, uvCopy, reqCorners, reqFaces, tagInputs, rep, err);
    std::vector<uint8_t> out;
    appendU32Le(out, static_cast<uint32_t>(st));
    appendU32Le(out, static_cast<uint32_t>(err.size()));
    appendU32Le(out, rep.hasUv ? 1u : 0u);
    appendU32Le(out, rep.uvCorners);
    appendU32Le(out, static_cast<uint32_t>(rep.materials.size()));
    if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
    if (st == Status::Ok) {
        if (rep.hasUv) {
            out.insert(out.end(), reinterpret_cast<const uint8_t*>(rep.uvSha256.data()), reinterpret_cast<const uint8_t*>(rep.uvSha256.data()) + 64u);
            for (const auto& uv : rep.uvSamples) {
                appendF32Le(out, uv[0]);
                appendF32Le(out, uv[1]);
            }
        }
        for (const auto& mr : rep.materials) {
            appendU32Le(out, mr.triangles);
            out.insert(out.end(), mr.faceSamples.begin(), mr.faceSamples.end());
        }
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_plan_v1(uint32_t op, const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::uv;
    setLastError("");
    if (!validInputBytes(data, bytes)) { setLastError("Invalid UV plan buffer"); return 0u; }
    size_t off = 0u;
    std::vector<uint8_t> out;

    if (op == 0u) {
        // parseUnwrapRequest: f64 padding, f64 scale, str method, str axis
        double padding = 0.01, scale = 1.0;
        std::string_view method, axis;
        if (!readF64Packet(data, bytes, off, padding) || !readF64Packet(data, bytes, off, scale) ||
            !readStrViewPacket(data, bytes, off, method) || !readStrViewPacket(data, bytes, off, axis)) {
            setLastError("Malformed uv.unwrap plan packet");
            return 0u;
        }
        UnwrapPlan plan{};
        std::string err;
        const Status st = parseUnwrapRequest(method, axis, padding, scale, plan, err);
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, static_cast<uint32_t>(plan.method));
        appendU32Le(out, plan.axis);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        appendF64Le(out, plan.padding);
        appendF64Le(out, plan.scale);
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 1u) {
        // validateTransformRequest
        uint32_t flags = 0u, tLen = 0u, sLen = 0u, pLen = 0u;
        double rotateDeg = 0.0, padding = 0.01;
        if (!readU32Packet(data, bytes, off, flags) || !readU32Packet(data, bytes, off, tLen) ||
            !readU32Packet(data, bytes, off, sLen) || !readU32Packet(data, bytes, off, pLen) ||
            !readF64Packet(data, bytes, off, rotateDeg) || !readF64Packet(data, bytes, off, padding)) {
            setLastError("Malformed uv.transform plan packet");
            return 0u;
        }
        TransformPlan plan{};
        std::string err;
        Status st = Status::Ok;
        const bool badExplicit = ((flags & 8u) && tLen != 2u) || ((flags & 16u) && sLen != 1u && sLen != 2u) || ((flags & 32u) && pLen != 2u);
        if (badExplicit || tLen > 8u || sLen > 8u || pLen > 8u) {
            st = Status::InvalidArgument;
            err = "Invalid UV transform vector arguments";
        } else if ((bytes - off) / 8u < static_cast<size_t>(tLen) + sLen + pLen) {
            setLastError("Truncated uv.transform plan packet");
            return 0u;
        } else {
            std::vector<double> t(tLen), s(sLen), p(pLen);
            for (uint32_t i = 0u; i < tLen; ++i) readF64Packet(data, bytes, off, t[i]);
            for (uint32_t i = 0u; i < sLen; ++i) readF64Packet(data, bytes, off, s[i]);
            for (uint32_t i = 0u; i < pLen; ++i) readF64Packet(data, bytes, off, p[i]);
            st = validateTransformRequest(t, s, (flags & 1u) != 0u, (flags & 2u) != 0u,
                                          rotateDeg, p, (flags & 4u) != 0u, padding, plan, err);
        }
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, plan.hasPivot ? 1u : 0u);
        appendU32Le(out, plan.normalize ? 1u : 0u);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        appendF64Le(out, plan.tx); appendF64Le(out, plan.ty);
        appendF64Le(out, plan.sx); appendF64Le(out, plan.sy);
        appendF64Le(out, plan.rotateDeg);
        appendF64Le(out, plan.pu); appendF64Le(out, plan.pv);
        appendF64Le(out, plan.padding);
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 2u) {
        // validateTemplateOptions + parseCssColorRgba8
        double width = 1024.0, height = 1024.0, lineWidth = 0.0;
        uint32_t hasLineWidth = 0u;
        std::string_view bg, ink;
        if (!readF64Packet(data, bytes, off, width) || !readF64Packet(data, bytes, off, height) ||
            !readF64Packet(data, bytes, off, lineWidth) || !readU32Packet(data, bytes, off, hasLineWidth) ||
            !readStrViewPacket(data, bytes, off, bg) || !readStrViewPacket(data, bytes, off, ink)) {
            setLastError("Malformed uv.renderTemplate options packet");
            return 0u;
        }
        uint32_t outW = 0u, outH = 0u, bgRgba = 0xff1f1b19u, inkRgba = 0xffd6e25cu;
        std::string err;
        const Status st = validateTemplateOptions(width, height, hasLineWidth != 0u, lineWidth, bg, ink,
                                                  outW, outH, bgRgba, inkRgba, err);
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, outW);
        appendU32Le(out, outH);
        appendU32Le(out, bgRgba);
        appendU32Le(out, inkRgba);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    if (op == 3u) {
        // validatePatchUvSet
        uint32_t cellCount = 0u, targetCount = 0u, newCoordCount = 0u, hasOld = 0u, oldCoordCount = 0u;
        if (!readU32Packet(data, bytes, off, cellCount) || !readU32Packet(data, bytes, off, targetCount) ||
            !readU32Packet(data, bytes, off, newCoordCount) || !readU32Packet(data, bytes, off, hasOld) ||
            !readU32Packet(data, bytes, off, oldCoordCount) ||
            cellCount > kU5aMaxItems || targetCount > kU5aMaxItems || newCoordCount > kU5aMaxItems || oldCoordCount > kU5aMaxItems) {
            setLastError("Malformed patch UV set header");
            return 0u;
        }
        const size_t u32Needed = static_cast<size_t>(cellCount) + targetCount + (static_cast<size_t>(targetCount) + 1u) +
                                 (hasOld ? (static_cast<size_t>(cellCount) + 1u) : 0u);
        const size_t coordBytes = (static_cast<size_t>(newCoordCount) + (hasOld ? static_cast<size_t>(oldCoordCount) : 0u)) * 16u;
        if (bytes - off < u32Needed * 4u || (bytes - off - u32Needed * 4u) < coordBytes) {
            setLastError("Truncated patch UV set payload");
            return 0u;
        }
        std::vector<uint32_t> cellSides(cellCount), targets(targetCount), loopOffsets(static_cast<size_t>(targetCount) + 1u);
        if (cellCount) { std::memcpy(cellSides.data(), data + off, static_cast<size_t>(cellCount) * 4u); off += static_cast<size_t>(cellCount) * 4u; }
        if (targetCount) { std::memcpy(targets.data(), data + off, static_cast<size_t>(targetCount) * 4u); off += static_cast<size_t>(targetCount) * 4u; }
        std::memcpy(loopOffsets.data(), data + off, loopOffsets.size() * 4u); off += loopOffsets.size() * 4u;
        std::vector<Vec2d> newCoords(newCoordCount);
        for (uint32_t i = 0u; i < newCoordCount; ++i) {
            readF64Packet(data, bytes, off, newCoords[i].x);
            readF64Packet(data, bytes, off, newCoords[i].y);
        }
        std::vector<uint32_t> oldOffsets;
        std::vector<Vec2d> oldCoords;
        if (hasOld) {
            oldOffsets.resize(static_cast<size_t>(cellCount) + 1u);
            std::memcpy(oldOffsets.data(), data + off, oldOffsets.size() * 4u); off += oldOffsets.size() * 4u;
            oldCoords.resize(oldCoordCount);
            for (uint32_t i = 0u; i < oldCoordCount; ++i) {
                readF64Packet(data, bytes, off, oldCoords[i].x);
                readF64Packet(data, bytes, off, oldCoords[i].y);
            }
        }
        bool changed = false;
        std::string err;
        const Status st = validatePatchUvSet(cellCount, cellSides, targets, loopOffsets, newCoords, oldOffsets, oldCoords, changed, err);
        appendU32Le(out, static_cast<uint32_t>(st));
        appendU32Le(out, changed ? 1u : 0u);
        appendU32Le(out, static_cast<uint32_t>(err.size()));
        if (!err.empty()) out.insert(out.end(), reinterpret_cast<const uint8_t*>(err.data()), reinterpret_cast<const uint8_t*>(err.data()) + err.size());
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown UV plan op");
    return 0u;
}

FRAME_WASM_EXPORT int32_t frame_wasm_normal_map_settings_v1(
    const uint8_t* pathPtr, uint32_t pathLen,
    const uint8_t* rgbaPtr, uint32_t width, uint32_t height,
    uint32_t* outWords16) {
    using namespace frame;
    if (!outWords16 || (reinterpret_cast<uintptr_t>(outWords16) % alignof(uint32_t)) != 0u ||
        !validInputBytes(outWords16, 64u)) return -1;
    if (!validInputBytes(pathPtr, pathLen)) return -1;
    const uint64_t pixels = static_cast<uint64_t>(width) * height;
    if (pixels > 0u && (!rgbaPtr || pixels > (1ull << 24) || !validInputBytes(rgbaPtr, static_cast<size_t>(pixels) * 4u))) return -1;
    auto overlaps = [](const void* a, size_t an, const void* b, size_t bn) noexcept {
        if (!an || !bn) return false;
        const uintptr_t as = reinterpret_cast<uintptr_t>(a), bs = reinterpret_cast<uintptr_t>(b);
        return as < bs + bn && bs < as + an;
    };
    if (overlaps(pathPtr, pathLen, outWords16, 64u) ||
        overlaps(rgbaPtr, static_cast<size_t>(pixels) * 4u, outWords16, 64u)) return -1;
    const std::string_view path = pathLen ? std::string_view(reinterpret_cast<const char*>(pathPtr), pathLen) : std::string_view{};
    const std::span<const u8> rgba = pixels ? std::span<const u8>(rgbaPtr, static_cast<size_t>(pixels) * 4u) : std::span<const u8>{};
    f32 denoise = 0.85f;
    const auto preset = normal_map::resolveNormalMapSettings(path, rgba, width, height, denoise);
    const uint32_t presetIdx = normal_map::presetIndexFromPath(path);
    auto fbits = [](f32 v) noexcept { return std::bit_cast<uint32_t>(v); };
    outWords16[0]  = preset.mode;
    outWords16[1]  = preset.hasRange ? 1u : 0u;
    outWords16[2]  = preset.hasFeature ? 1u : 0u;
    outWords16[3]  = fbits(denoise);
    outWords16[4]  = fbits(preset.gamma);
    outWords16[5]  = fbits(preset.rangeMin);
    outWords16[6]  = fbits(preset.rangeMax);
    outWords16[7]  = fbits(preset.strength);
    outWords16[8]  = fbits(preset.bands[0]);
    outWords16[9]  = fbits(preset.bands[1]);
    outWords16[10] = fbits(preset.bands[2]);
    outWords16[11] = fbits(preset.feature[0]);
    outWords16[12] = fbits(preset.feature[1]);
    outWords16[13] = fbits(preset.feature[2]);
    outWords16[14] = fbits(preset.feature[3]);
    outWords16[15] = presetIdx;
    return 0;
}

// =============================================================================
// U4n Portable Replica Graph, Relative Frames, Surface Cofactor, Dirty Closure,
// Bounded Materialization / ObjectFrame Packing & Pick Conjugation (Zero-JSON ABI)
// =============================================================================

namespace {

inline bool rangesOverlapU4n(const void* a, size_t an, const void* b, size_t bn) noexcept {
    if (!an || !bn) return false;
    const uintptr_t as = reinterpret_cast<uintptr_t>(a);
    const uintptr_t bs = reinterpret_cast<uintptr_t>(b);
    return as < bs + bn && bs < as + an;
}

inline bool readU64Packet(const uint8_t* data, size_t bytes, size_t& off, uint64_t& out) noexcept {
    if (bytes - off < 8u) return false;
    std::memcpy(&out, data + off, 8u);
    off += 8u;
    return true;
}

inline void appendU64Le(std::vector<uint8_t>& out, uint64_t v) {
    const size_t at = out.size();
    out.resize(at + 8u);
    std::memcpy(out.data() + at, &v, 8u);
}

inline bool readPackedFramePacket(const uint8_t* data, size_t bytes, size_t& off, frame::editor::PackedFrame& out) noexcept {
    if (bytes - off < 96u) return false;
    std::memcpy(out.data(), data + off, 96u);
    off += 96u;
    return true;
}

inline void appendPackedFrameLe(std::vector<uint8_t>& out, const frame::editor::PackedFrame& pf) {
    const size_t at = out.size();
    out.resize(at + 96u);
    std::memcpy(out.data() + at, pf.data(), 96u);
}

inline bool readSymSpecPacket(const uint8_t* data, size_t bytes, size_t& off, frame::editor::replica::SymmetrySpec& s) noexcept {
    if (bytes - off < 16u) return false;
    s.axisMask     = data[off + 0u];
    s.primaryAxis  = data[off + 1u];
    s.keepOriginal = data[off + 2u];
    s.pad_         = 0u;
    off += 8u;
    return readF64Packet(data, bytes, off, s.offsetMm);
}

inline bool readClonerSpecPacket(const uint8_t* data, size_t bytes, size_t& off, frame::editor::replica::ClonerSpec& c) noexcept {
    if (bytes - off < 176u) return false;
    if (data[off + 0u] > 3u || data[off + 1u] > 3u) return false;
    c.mode          = static_cast<frame::ClonerMode>(data[off + 0u]);
    c.surfaceDist   = static_cast<frame::editor::replica::ClonerSurfaceDist>(data[off + 1u]);
    c.alignToCircle = data[off + 2u];
    c.uniformScale  = data[off + 3u];
    c.splineTangent = data[off + 4u];
    c.hasSplinePath = data[off + 5u];
    off += 8u;
    if (!readU32Packet(data, bytes, off, c.countX) || !readU32Packet(data, bytes, off, c.countY) ||
        !readU32Packet(data, bytes, off, c.countZ) || !readU32Packet(data, bytes, off, c.count) ||
        !readU32Packet(data, bytes, off, c.seed)   || !readU32Packet(data, bytes, off, c.externalCount)) return false;
    for (int i = 0; i < 3; ++i) if (!readF64Packet(data, bytes, off, c.spacingMm[i])) return false;
    if (!readF64Packet(data, bytes, off, c.radiusMm) || !readF64Packet(data, bytes, off, c.startAngleDeg) ||
        !readF64Packet(data, bytes, off, c.endAngleDeg) || !readF64Packet(data, bytes, off, c.splineStepMm) ||
        !readF64Packet(data, bytes, off, c.splineOffsetMm) || !readF64Packet(data, bytes, off, c.poissonRadiusMm)) return false;
    for (int i = 0; i < 3; ++i) if (!readF64Packet(data, bytes, off, c.randomPosMm[i])) return false;
    for (int i = 0; i < 3; ++i) if (!readF64Packet(data, bytes, off, c.randomAngleDeg[i])) return false;
    for (int i = 0; i < 3; ++i) if (!readF64Packet(data, bytes, off, c.randomScale[i])) return false;
    return true;
}

constexpr uint32_t kU4nMaxNodes   = 2000000u;
constexpr uint32_t kU4nMaxQueries = 1000000u;
constexpr uint32_t kU4nMaxSlice   = 1000000u;

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_relative_frame_v1(
    const uint8_t* ptr, uint32_t bytes, double* outMatrices16, uint32_t maxQueries) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!ptr || bytes < 16u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid relative frame packet");
        return kNone;
    }
    size_t off = 0u;
    uint32_t magic = 0u, nodeCount = 0u, queryCount = 0u, flags = 0u;
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x31465252u ||
        !readU32Packet(ptr, bytes, off, nodeCount) || !readU32Packet(ptr, bytes, off, queryCount) ||
        !readU32Packet(ptr, bytes, off, flags) ||
        nodeCount > kU4nMaxNodes || queryCount > kU4nMaxQueries || queryCount > maxQueries) {
        setLastError("Malformed relative frame header");
        return kNone;
    }
    if (queryCount > 0u) {
        const size_t outBytes = static_cast<size_t>(queryCount) * 16u * sizeof(double);
        if (!outMatrices16 || (reinterpret_cast<uintptr_t>(outMatrices16) % alignof(double)) != 0u ||
            !validInputBytes(outMatrices16, outBytes) ||
            rangesOverlapU4n(ptr, bytes, outMatrices16, outBytes)) {
            setLastError("Invalid relative frame output buffer");
            return kNone;
        }
    }
    constexpr size_t kNodeWireBytes = 16u + 96u * 3u; // 304 bytes
    if ((bytes - off) / kNodeWireBytes < nodeCount) {
        setLastError("Truncated relative frame node table");
        return kNone;
    }
    std::vector<SceneNode> nodes(nodeCount);
    for (uint32_t i = 0u; i < nodeCount; ++i) {
        auto& rn = nodes[i];
        if (!readU32Packet(ptr, bytes, off, rn.parent) || !readU32Packet(ptr, bytes, off, rn.sourceSlot) ||
            !readU32Packet(ptr, bytes, off, rn.flags) || bytes - off < 4u) {
            setLastError("Truncated relative frame node entry");
            return kNone;
        }
        rn.kind = static_cast<NodeKind>(ptr[off]);
        off += 4u;
        if (!readPackedFramePacket(ptr, bytes, off, rn.localMm) ||
            !readPackedFramePacket(ptr, bytes, off, rn.worldMm) ||
            !readPackedFramePacket(ptr, bytes, off, rn.pivotMm)) {
            setLastError("Truncated relative frame node matrices");
            return kNone;
        }
    }

    const bool hasHops = (flags & 1u) != 0u;
    std::vector<uint32_t> hops;
    for (uint32_t q = 0u; q < queryCount; ++q) {
        uint32_t srcSlot = kNone, tgtSlot = kNone;
        if (!readU32Packet(ptr, bytes, off, srcSlot) || !readU32Packet(ptr, bytes, off, tgtSlot)) {
            setLastError("Truncated relative frame query");
            return kNone;
        }
        frame::Mat4d rel{};
        bool ok = false;
        if (hasHops) {
            uint32_t hopCount = 0u;
            if (!readU32Packet(ptr, bytes, off, hopCount) || hopCount > nodeCount + 2u ||
                (bytes - off) / 4u < hopCount) {
                setLastError("Truncated spline occurrence hop chain");
                return kNone;
            }
            hops.resize(hopCount);
            if (hopCount) {
                std::memcpy(hops.data(), ptr + off, static_cast<size_t>(hopCount) * 4u);
                off += static_cast<size_t>(hopCount) * 4u;
            }
            ok = splineOccurrenceFrame(nodes, srcSlot, tgtSlot, hops, rel);
        } else {
            ok = objectRelativeFrame(nodes, srcSlot, tgtSlot, rel);
        }
        if (!ok) {
            setLastError("Invalid affine parent chain");
            return kNone;
        }
        std::memcpy(outMatrices16 + static_cast<size_t>(q) * 16u, rel.m, sizeof(rel.m));
    }
    return queryCount;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_cofactor_v1(
    const double* worldMat16, double* outColsAndInv15) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!worldMat16 || !outColsAndInv15 ||
        (reinterpret_cast<uintptr_t>(worldMat16) % alignof(double)) != 0u ||
        (reinterpret_cast<uintptr_t>(outColsAndInv15) % alignof(double)) != 0u ||
        !validInputBytes(worldMat16, 16u * sizeof(double)) ||
        !validInputBytes(outColsAndInv15, 15u * sizeof(double)) ||
        rangesOverlapU4n(worldMat16, 16u * sizeof(double), outColsAndInv15, 15u * sizeof(double))) {
        setLastError("Invalid surface cofactor buffers");
        return 0u;
    }
    frame::Mat4d world{};
    std::memcpy(world.m, worldMat16, sizeof(world.m));
    const CofactorMeasure m = computeSurfaceCofactorMeasure(world);
    if (!m.valid) {
        std::memset(outColsAndInv15, 0, 15u * sizeof(double));
        return 0u;
    }
    std::memcpy(outColsAndInv15, m.cols9, sizeof(m.cols9));
    std::memcpy(outColsAndInv15 + 9u, m.invariants6, sizeof(m.invariants6));
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_dirty_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!ptr || bytes < 24u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid replica dirty closure packet");
        return 0u;
    }
    size_t off = 0u;
    uint32_t magic = 0u, nodeCount = 0u, nTx = 0u, nVis = 0u, nGeo = 0u, nParam = 0u;
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x31434452u ||
        !readU32Packet(ptr, bytes, off, nodeCount) || !readU32Packet(ptr, bytes, off, nTx) ||
        !readU32Packet(ptr, bytes, off, nVis) || !readU32Packet(ptr, bytes, off, nGeo) ||
        !readU32Packet(ptr, bytes, off, nParam) ||
        nodeCount > kU4nMaxNodes || nTx > kU4nMaxNodes || nVis > kU4nMaxNodes ||
        nGeo > kU4nMaxNodes || nParam > kU4nMaxNodes) {
        setLastError("Malformed replica dirty closure header");
        return 0u;
    }
    const uint64_t needBytes = uint64_t(nodeCount) * 16u +
                               (uint64_t(nTx) + nVis + nGeo + nParam) * 4u;
    if (bytes - off < needBytes) {
        setLastError("Truncated replica dirty closure payload");
        return 0u;
    }
    std::vector<DirtyNode> nodes(nodeCount);
    for (uint32_t i = 0u; i < nodeCount; ++i) {
        readU32Packet(ptr, bytes, off, nodes[i].parent);
        readU32Packet(ptr, bytes, off, nodes[i].sourceSlot);
        readU32Packet(ptr, bytes, off, nodes[i].flags);
        nodes[i].kind = static_cast<NodeKind>(ptr[off]);
        off += 4u;
    }
    auto readIds = [&](uint32_t cnt) {
        std::vector<uint32_t> v(cnt);
        if (cnt) {
            std::memcpy(v.data(), ptr + off, static_cast<size_t>(cnt) * 4u);
            off += static_cast<size_t>(cnt) * 4u;
        }
        return v;
    };
    const auto tx    = readIds(nTx);
    const auto vis   = readIds(nVis);
    const auto geo   = readIds(nGeo);
    const auto param = readIds(nParam);

    DirtyClosureRequest req{tx, vis, geo, param};
    std::vector<uint32_t> dirtyOwners;
    if (!computeDirtyReplicaClosure(nodes, req, dirtyOwners)) {
        setLastError("Failed computing dirty replica closure");
        return 0u;
    }
    std::vector<uint8_t> out;
    out.reserve(4u + dirtyOwners.size() * 4u);
    appendU32Le(out, static_cast<uint32_t>(dirtyOwners.size()));
    for (uint32_t s : dirtyOwners) appendU32Le(out, s);
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_eval_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!ptr || bytes < 64u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid replica eval packet");
        return 0u;
    }
    size_t off = 0u;
    uint32_t magic = 0u, nodeCount = 0u, symCount = 0u, clonerCount = 0u;
    uint32_t consumedCount = 0u, reqCount = 0u, flags = 0u, pad0 = 0u;
    LayoutBudget budget{};
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x314C5052u ||
        !readU32Packet(ptr, bytes, off, nodeCount) || !readU32Packet(ptr, bytes, off, symCount) ||
        !readU32Packet(ptr, bytes, off, clonerCount) || !readU32Packet(ptr, bytes, off, consumedCount) ||
        !readU32Packet(ptr, bytes, off, reqCount) || !readU32Packet(ptr, bytes, off, flags) ||
        !readU32Packet(ptr, bytes, off, pad0) ||
        !readU64Packet(ptr, bytes, off, budget.baseMeshes) || !readU64Packet(ptr, bytes, off, budget.baseCurves) ||
        !readU64Packet(ptr, bytes, off, budget.baseFaces) || !readU64Packet(ptr, bytes, off, budget.maxBytes) ||
        nodeCount > kU4nMaxNodes || symCount > kU4nMaxNodes || clonerCount > kU4nMaxNodes ||
        consumedCount > kU4nMaxNodes || reqCount > kU4nMaxNodes) {
        setLastError("Malformed replica eval header");
        return 0u;
    }
    const uint64_t needBytes = uint64_t(nodeCount) * 352u + uint64_t(symCount) * 16u +
                               uint64_t(clonerCount) * 176u + uint64_t(consumedCount) * 12u +
                               uint64_t(reqCount) * 4u;
    if (bytes - off < needBytes) {
        setLastError("Truncated replica eval payload");
        return 0u;
    }
    std::vector<SceneNode> nodes(nodeCount);
    for (uint32_t i = 0u; i < nodeCount; ++i) {
        auto& rn = nodes[i];
        readU32Packet(ptr, bytes, off, rn.parent);
        readU32Packet(ptr, bytes, off, rn.sourceSlot);
        readU32Packet(ptr, bytes, off, rn.clonerSpecIdx);
        readU32Packet(ptr, bytes, off, rn.symmetrySpecIdx);
        readU32Packet(ptr, bytes, off, rn.ownMaterialId);
        readU32Packet(ptr, bytes, off, rn.triangleCount);
        readU32Packet(ptr, bytes, off, rn.vertexCount);
        readU32Packet(ptr, bytes, off, rn.flags);
        rn.kind = static_cast<NodeKind>(ptr[off]);
        off += 8u;
        readPackedFramePacket(ptr, bytes, off, rn.localMm);
        readPackedFramePacket(ptr, bytes, off, rn.worldMm);
        readPackedFramePacket(ptr, bytes, off, rn.pivotMm);
        for (int k = 0; k < 3; ++k) readF64Packet(ptr, bytes, off, rn.meshLocalOriginMm[k]);
    }
    std::vector<SymmetrySpec> syms(symCount);
    for (uint32_t i = 0u; i < symCount; ++i) {
        if (!readSymSpecPacket(ptr, bytes, off, syms[i])) {
            setLastError("Malformed Symmetry spec");
            return 0u;
        }
    }
    std::vector<ClonerSpec> cloners(clonerCount);
    for (uint32_t i = 0u; i < clonerCount; ++i) {
        if (!readClonerSpecPacket(ptr, bytes, off, cloners[i])) {
            setLastError("Malformed Cloner spec");
            return 0u;
        }
    }
    std::vector<ConsumedEdge> consumed(consumedCount);
    for (uint32_t i = 0u; i < consumedCount; ++i) {
        if (!readU32Packet(ptr, bytes, off, consumed[i].generatorSlot) ||
            !readU32Packet(ptr, bytes, off, consumed[i].childSlot) ||
            !readU32Packet(ptr, bytes, off, consumed[i].leafSourceSlot)) {
            setLastError("Truncated consumed edge list");
            return 0u;
        }
    }
    std::vector<uint32_t> reqOwners(reqCount);
    if (reqCount) {
        const size_t reqBytes = static_cast<size_t>(reqCount) * 4u;
        if (bytes - off < reqBytes) {
            setLastError("Truncated requested owners list");
            return 0u;
        }
        std::memcpy(reqOwners.data(), ptr + off, reqBytes);
        off += reqBytes;
    }

    EvalPlan plan{};
    if (!evaluateReplicaGraph(nodes, syms, cloners, consumed, reqOwners, budget, (flags & 1u) != 0u, plan)) {
        setLastError("Replica graph evaluation failed");
        return 0u;
    }
    const size_t consumedPad = (nodeCount + 3u) & ~3u;
    std::vector<uint8_t> out;
    out.reserve(48u + nodeCount * 4u + consumedPad + plan.outcomes.size() * 28u + plan.runs.size() * 232u);
    appendU32Le(out, nodeCount);
    appendU32Le(out, static_cast<uint32_t>(plan.outcomes.size()));
    appendU32Le(out, static_cast<uint32_t>(plan.runs.size()));
    appendU32Le(out, 0u);
    appendU64Le(out, plan.totalMeshes);
    appendU64Le(out, plan.totalCurves);
    appendU64Le(out, plan.totalFaces);
    appendU64Le(out, 0u);
    for (uint32_t vf : plan.visibilityFlags) appendU32Le(out, vf);
    for (uint8_t c : plan.sourceConsumed) out.push_back(c);
    for (size_t p = nodeCount; p < consumedPad; ++p) out.push_back(0u);
    for (const auto& oc : plan.outcomes) {
        appendU32Le(out, oc.ownerSlot);
        appendU32Le(out, static_cast<uint32_t>(oc.status));
        appendU32Le(out, oc.firstRun);
        appendU32Le(out, oc.runCount);
        appendU32Le(out, oc.totalCopies);
        appendU32Le(out, oc.errorCode);
        appendU32Le(out, oc.recoverable ? 1u : 0u);
    }
    for (const auto& r : plan.runs) {
        appendU32Le(out, r.ownerSlot);
        appendU32Le(out, r.directSourceSlot);
        appendU32Le(out, r.canonicalSourceSlot);
        appendU32Le(out, r.symmetrySourceSlot);
        appendU32Le(out, r.materialId);
        appendU32Le(out, r.flags);
        appendU32Le(out, r.firstPlacement);
        appendU32Le(out, r.stride);
        appendU32Le(out, r.copyCount);
        appendU32Le(out, r.symmetryMirrorStart);
        appendPackedFrameLe(out, r.sourceRelativeMm);
        appendPackedFrameLe(out, r.symSourceToOccMm);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_materialize_v1(
    const uint8_t* ptr, uint32_t bytes,
    double* outWorldAndLocal32, uint32_t* outObjectFrameWords32, uint32_t maxCount) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!ptr || bytes < 88u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid replica materialize packet");
        return kNone;
    }
    size_t off = 0u;
    uint32_t magic = 0u, ownerKind = 0u, sliceOffset = 0u, sliceCount = 0u;
    uint32_t flags = 0u, isoColor = 0xff6a5a2eu, faceBaseStep = 0u, firstFaceBasePlusOne = 1u;
    uint32_t firstPlacement = 0u, stride = 1u, copyCount = 0u, symMirrorStart = 0u;
    uint32_t reserved0 = 0u, reserved1 = 0u, reserved2 = 0u, reserved3 = 0u;
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x31544D52u ||
        !readU32Packet(ptr, bytes, off, ownerKind) || !readU32Packet(ptr, bytes, off, sliceOffset) ||
        !readU32Packet(ptr, bytes, off, sliceCount) || !readU32Packet(ptr, bytes, off, flags) ||
        !readU32Packet(ptr, bytes, off, isoColor) || !readU32Packet(ptr, bytes, off, faceBaseStep) ||
        !readU32Packet(ptr, bytes, off, firstFaceBasePlusOne) ||
        !readU32Packet(ptr, bytes, off, firstPlacement) || !readU32Packet(ptr, bytes, off, stride) ||
        !readU32Packet(ptr, bytes, off, copyCount) || !readU32Packet(ptr, bytes, off, symMirrorStart) ||
        !readU32Packet(ptr, bytes, off, reserved0) || !readU32Packet(ptr, bytes, off, reserved1) ||
        !readU32Packet(ptr, bytes, off, reserved2) || !readU32Packet(ptr, bytes, off, reserved3) ||
        (ownerKind != 0u && ownerKind != 10u && ownerKind != 11u && ownerKind != 12u) ||
        sliceCount > kU4nMaxSlice || sliceCount > maxCount) {
        setLastError("Malformed replica materialize header");
        return kNone;
    }
    const bool writeMats = (flags & 1u) != 0u;
    const bool writeFrames = (flags & 2u) != 0u;
    const bool hasSurf = (flags & 4u) != 0u;
    const bool splineGen = (flags & 16u) != 0u;
    const bool splineHi  = (flags & 32u) != 0u;

    double originMm[3]{0.0, 0.0, 0.0};
    for (int k = 0; k < 3; ++k) {
        if (!readF64Packet(ptr, bytes, off, originMm[k]) || !std::isfinite(originMm[k])) {
            setLastError("Non-finite replica materialize origin");
            return kNone;
        }
    }
    if (sliceCount == 0u) return 0u;
    if (writeFrames && faceBaseStep > 0u &&
        (uint64_t(sliceCount - 1u) > (uint64_t(0xffffffffu) - uint64_t(firstFaceBasePlusOne)) / uint64_t(faceBaseStep))) {
        setLastError("Face ID range exceeds 32-bit viewport limit");
        return kNone;
    }
    const size_t matBytes = writeMats ? static_cast<size_t>(sliceCount) * 32u * sizeof(double) : 0u;
    const size_t frmBytes = writeFrames ? static_cast<size_t>(sliceCount) * 32u * sizeof(uint32_t) : 0u;
    if (writeMats && (!outWorldAndLocal32 || (reinterpret_cast<uintptr_t>(outWorldAndLocal32) % alignof(double)) != 0u ||
                      !validInputBytes(outWorldAndLocal32, matBytes) ||
                      rangesOverlapU4n(ptr, bytes, outWorldAndLocal32, matBytes))) {
        setLastError("Invalid replica materialize matrix output");
        return kNone;
    }
    if (writeFrames && (!outObjectFrameWords32 || (reinterpret_cast<uintptr_t>(outObjectFrameWords32) % alignof(uint32_t)) != 0u ||
                        !validInputBytes(outObjectFrameWords32, frmBytes) ||
                        rangesOverlapU4n(ptr, bytes, outObjectFrameWords32, frmBytes) ||
                        (writeMats && rangesOverlapU4n(outWorldAndLocal32, matBytes, outObjectFrameWords32, frmBytes)))) {
        setLastError("Invalid replica materialize frame output");
        return kNone;
    }

    // Mode 0: direct batch ObjectFrame packing from caller-supplied Float64 4x4 world matrices.
    if (ownerKind == 0u) {
        if (!writeFrames) return 0u;
        const size_t need = static_cast<size_t>(sliceCount) * 16u * sizeof(double);
        if (bytes - off < need) {
            setLastError("Truncated batch ObjectFrame matrix input");
            return kNone;
        }
        for (uint32_t k = 0u; k < sliceCount; ++k) {
            frame::Mat4d wm{};
            std::memcpy(wm.m, ptr + off + static_cast<size_t>(k) * 128u, 128u);
            const uint32_t fb = firstFaceBasePlusOne + k * faceBaseStep;
            frame::Mat4d inv{};
            if (!packWebGpuObjectFrame(wm, originMm, isoColor, splineGen, splineHi, fb,
                                       outObjectFrameWords32 + static_cast<size_t>(k) * 32u,
                                       writeMats ? &inv : nullptr)) {
                setLastError("Singular or non-finite ObjectFrame matrix");
                return kNone;
            }
            if (writeMats) {
                std::memcpy(outWorldAndLocal32 + static_cast<size_t>(k) * 32u, wm.m, 128u);
                std::memcpy(outWorldAndLocal32 + static_cast<size_t>(k) * 32u + 16u, inv.m, 128u);
            }
        }
        return sliceCount;
    }

    frame::editor::PackedFrame ownerWorldMm{}, sourceRelMm{}, symPrefixMm{};
    if (!readPackedFramePacket(ptr, bytes, off, ownerWorldMm) ||
        !readPackedFramePacket(ptr, bytes, off, sourceRelMm) ||
        !readPackedFramePacket(ptr, bytes, off, symPrefixMm)) {
        setLastError("Truncated replica materialize transforms");
        return kNone;
    }

    SceneNode miniOwner{};
    miniOwner.kind = static_cast<NodeKind>(ownerKind);
    miniOwner.worldMm = ownerWorldMm;
    std::vector<SymmetrySpec> syms;
    std::vector<ClonerSpec> cloners;
    frame::Mat4d surfTargetWorld{};
    std::vector<double> surfSamplesBuf;

    if (miniOwner.kind == NodeKind::Symmetry) {
        SymmetrySpec ss{};
        if (!readSymSpecPacket(ptr, bytes, off, ss)) {
            setLastError("Truncated Symmetry spec");
            return kNone;
        }
        miniOwner.symmetrySpecIdx = 0u;
        syms.push_back(ss);
    } else if (miniOwner.kind == NodeKind::Cloner) {
        ClonerSpec cs{};
        if (!readClonerSpecPacket(ptr, bytes, off, cs)) {
            setLastError("Truncated Cloner spec");
            return kNone;
        }
        miniOwner.clonerSpecIdx = 0u;
        cloners.push_back(cs);
        if (hasSurf) {
            frame::editor::PackedFrame tgtPf{};
            if (!readPackedFramePacket(ptr, bytes, off, tgtPf)) {
                setLastError("Truncated Cloner surface target transform");
                return kNone;
            }
            surfTargetWorld = frame::Mat4d::unpackAffine(tgtPf.data());
            const size_t sampBytes = static_cast<size_t>(sliceCount) * 6u * sizeof(double);
            if (bytes - off < sampBytes) {
                setLastError("Truncated Cloner surface samples");
                return kNone;
            }
            surfSamplesBuf.resize(static_cast<size_t>(sliceCount) * 6u);
            std::memcpy(surfSamplesBuf.data(), ptr + off, sampBytes);
            off += sampBytes;
        }
    }

    ReplicaRun run{};
    run.ownerSlot           = 0u;
    run.firstPlacement      = firstPlacement;
    run.stride              = std::max(stride, 1u);
    run.copyCount           = copyCount;
    run.symmetryMirrorStart = symMirrorStart;
    run.sourceRelativeMm    = sourceRelMm;
    run.symSourceToOccMm    = symPrefixMm;

    std::vector<frame::editor::replica::EvaluatedOccurrence> occs(sliceCount);
    if (!materializeRunSlice(run, std::span<const SceneNode>(&miniOwner, 1u), syms, cloners,
                             nullptr, hasSurf ? surfSamplesBuf.data() : nullptr,
                             hasSurf ? &surfTargetWorld : nullptr,
                             sliceOffset, sliceCount, occs)) {
        setLastError("Failed materializing replica run slice");
        return kNone;
    }
    for (uint32_t k = 0u; k < sliceCount; ++k) {
        const frame::Mat4d wm = frame::Mat4d::unpackAffine(occs[k].worldMm.data());
        const frame::Mat4d lm = frame::Mat4d::unpackAffine(occs[k].localToOwnerMm.data());
        if (writeMats) {
            std::memcpy(outWorldAndLocal32 + static_cast<size_t>(k) * 32u, wm.m, 128u);
            std::memcpy(outWorldAndLocal32 + static_cast<size_t>(k) * 32u + 16u, lm.m, 128u);
        }
        if (writeFrames) {
            const uint32_t fb = firstFaceBasePlusOne + k * faceBaseStep;
            if (!packWebGpuObjectFrame(wm, originMm, isoColor, splineGen, splineHi, fb,
                                       outObjectFrameWords32 + static_cast<size_t>(k) * 32u, nullptr)) {
                setLastError("Non-finite ObjectFrame in replica run");
                return kNone;
            }
        }
    }
    return sliceCount;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_pick_v1(
    const uint8_t* ptr, uint32_t bytes, double* outSymToOcc12, uint32_t* outSelectedAndFlags2) {
    using namespace frame::editor::replica;
    setLastError("");
    if (!ptr || bytes < 304u || !validInputBytes(ptr, bytes) ||
        !outSymToOcc12 || !outSelectedAndFlags2 ||
        (reinterpret_cast<uintptr_t>(outSymToOcc12) % alignof(double)) != 0u ||
        (reinterpret_cast<uintptr_t>(outSelectedAndFlags2) % alignof(uint32_t)) != 0u ||
        !validInputBytes(outSymToOcc12, 12u * sizeof(double)) ||
        !validInputBytes(outSelectedAndFlags2, 2u * sizeof(uint32_t)) ||
        rangesOverlapU4n(ptr, bytes, outSymToOcc12, 12u * sizeof(double)) ||
        rangesOverlapU4n(ptr, bytes, outSelectedAndFlags2, 2u * sizeof(uint32_t)) ||
        rangesOverlapU4n(outSymToOcc12, 12u * sizeof(double), outSelectedAndFlags2, 2u * sizeof(uint32_t))) {
        setLastError("Invalid replica pick buffers");
        return 0u;
    }
    size_t off = 0u;
    uint32_t magic = 0u, ownerSlot = kNone, symSrcSlot = kNone, flags = 0u;
    frame::editor::PackedFrame occW{}, symPrefix{}, srcMeshW{};
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x314B5052u ||
        !readU32Packet(ptr, bytes, off, ownerSlot) || !readU32Packet(ptr, bytes, off, symSrcSlot) ||
        !readU32Packet(ptr, bytes, off, flags) ||
        !readPackedFramePacket(ptr, bytes, off, occW) ||
        !readPackedFramePacket(ptr, bytes, off, symPrefix) ||
        !readPackedFramePacket(ptr, bytes, off, srcMeshW)) {
        setLastError("Malformed replica pick packet");
        return 0u;
    }
    SceneNode mini[2]{};
    frame::editor::replica::EvaluatedOccurrence occ{};
    occ.ownerSlot           = 0u;
    occ.symmetrySourceSlot  = ((flags & 1u) != 0u && symSrcSlot != kNone) ? 1u : kNone;
    occ.flags               = (flags & 1u) ? kOccFromSymmetry : 0u;
    occ.worldMm             = occW;
    occ.symSourceToOccMm    = symPrefix;
    const frame::Mat4d srcMat = frame::Mat4d::unpackAffine(srcMeshW.data());
    PickResolution res{};
    if (!resolvePickOccurrence(occ, std::span<const SceneNode>(mini, 2u), res,
                               (flags & 2u) ? &srcMat : nullptr)) {
        setLastError("Replica pick conjugation failed");
        return 0u;
    }
    std::memcpy(outSymToOcc12, res.sourceToOccMm.data(), 12u * sizeof(double));
    outSelectedAndFlags2[0] = res.isSymmetryOccurrence ? symSrcSlot : ownerSlot;
    outSelectedAndFlags2[1] = res.isSymmetryOccurrence ? 1u : 0u;
    return 1u;
}

// =============================================================================
// U4o: Portable Spline Ops Planning, Patch Remap, Mesh Ops Planning & Clearance Plan
// =============================================================================

namespace {

struct U4oBinReader {
    const uint8_t* ptr = nullptr;
    size_t         len = 0;
    size_t         pos = 0;

    bool rem(size_t n) const noexcept { return pos <= len && n <= len - pos; }
    bool tag(const char t[4]) noexcept {
        if (!rem(4u) || std::memcmp(ptr + pos, t, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool u8v(uint8_t& v) noexcept {
        if (!rem(1u)) return false;
        v = ptr[pos++];
        return true;
    }
    bool u32v(uint32_t& v) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&v, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool i32v(int32_t& v) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&v, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool i64v(int64_t& v) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&v, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool f64v(double& v) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&v, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool canCount(uint32_t n, size_t perElem) const noexcept {
        if (perElem == 0u) return true;
        return pos <= len && static_cast<size_t>(n) <= (len - pos) / perElem;
    }
    bool str(std::string& out) {
        uint32_t n = 0u;
        if (!u32v(n) || !rem(n)) return false;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
    bool strView(std::string_view& out) noexcept {
        uint32_t n = 0u;
        if (!u32v(n) || !rem(n)) return false;
        out = {reinterpret_cast<const char*>(ptr + pos), n};
        pos += n;
        return true;
    }
    bool u32Vec(std::vector<uint32_t>& out) {
        uint32_t n = 0u;
        if (!u32v(n) || !canCount(n, 4u)) return false;
        out.resize(n);
        if (n > 0u) {
            std::memcpy(out.data(), ptr + pos, static_cast<size_t>(n) * 4u);
            pos += static_cast<size_t>(n) * 4u;
        }
        return true;
    }
    bool i64Vec(std::vector<int64_t>& out) {
        uint32_t n = 0u;
        if (!u32v(n) || !canCount(n, 8u)) return false;
        out.resize(n);
        if (n > 0u) {
            std::memcpy(out.data(), ptr + pos, static_cast<size_t>(n) * 8u);
            pos += static_cast<size_t>(n) * 8u;
        }
        return true;
    }
};

struct U4oBinWriter {
    std::vector<uint8_t> data;
    void tag(const char t[4]) { data.insert(data.end(), t, t + 4u); }
    void u8v(uint8_t v) { data.push_back(v); }
    void u32v(uint32_t v) {
        const size_t o = data.size();
        data.resize(o + 4u);
        std::memcpy(data.data() + o, &v, 4u);
    }
    void f64v(double v) {
        const size_t o = data.size();
        data.resize(o + 8u);
        std::memcpy(data.data() + o, &v, 8u);
    }
    void str(std::string_view s) {
        u32v(static_cast<uint32_t>(s.size()));
        if (!s.empty()) {
            const auto* p = reinterpret_cast<const uint8_t*>(s.data());
            data.insert(data.end(), p, p + s.size());
        }
    }
    void u32List(std::span<const uint32_t> vals) {
        u32v(static_cast<uint32_t>(vals.size()));
        if (!vals.empty()) {
            const size_t o = data.size();
            const size_t nb = vals.size() * 4u;
            data.resize(o + nb);
            std::memcpy(data.data() + o, vals.data(), nb);
        }
    }
};

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_edit_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::spline_ops;
    setLastError("");
    if (!ptr || bytes < 28u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid splineEditPlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t op = 0u, flags = 0u, elemModeRaw = 0u, subOp = 0u;
    double scalarParam = 0.0;
    uint32_t vertexCount = 0u, segCount = 0u, cellCount = 0u;
    if (!r.tag("SEP1") || !r.u8v(op) || !r.u8v(flags) || !r.u8v(elemModeRaw) || !r.u8v(subOp) ||
        !r.f64v(scalarParam) || !r.u32v(vertexCount) || !r.u32v(segCount) || !r.u32v(cellCount) ||
        op > 6u || elemModeRaw > 3u) {
        setLastError("Malformed SEP1 header");
        return 0u;
    }
    const uint64_t topoBytes = static_cast<uint64_t>(segCount) * 9ull + static_cast<uint64_t>(vertexCount);
    if (topoBytes > static_cast<uint64_t>(r.len - r.pos)) {
        setLastError("Malformed SEP1 topology counts");
        return 0u;
    }
    std::vector<std::array<uint32_t, 2>> segEnds(segCount);
    for (uint32_t i = 0; i < segCount; ++i) {
        if (!r.u32v(segEnds[i][0]) || !r.u32v(segEnds[i][1])) {
            setLastError("Malformed SEP1 segment endpoints");
            return 0u;
        }
    }
    std::vector<uint8_t> segFlags(segCount);
    if (segCount > 0u) {
        std::memcpy(segFlags.data(), r.ptr + r.pos, segCount);
        r.pos += segCount;
    }
    std::vector<uint8_t> vertFreeFlags(vertexCount);
    if (vertexCount > 0u) {
        std::memcpy(vertFreeFlags.data(), r.ptr + r.pos, vertexCount);
        r.pos += vertexCount;
    }
    std::vector<uint32_t> cellOffsets, cellEdges;
    if (cellCount > 0u) {
        if (cellCount == UINT32_MAX || !r.canCount(cellCount + 1u, 4u)) {
            setLastError("Malformed SEP1 cell offsets");
            return 0u;
        }
        cellOffsets.resize(static_cast<size_t>(cellCount) + 1u);
        std::memcpy(cellOffsets.data(), r.ptr + r.pos, cellOffsets.size() * 4u);
        r.pos += cellOffsets.size() * 4u;
        const uint32_t totalCellEdges = cellOffsets.back();
        if (!r.canCount(totalCellEdges, 4u)) {
            setLastError("Malformed SEP1 cell edges");
            return 0u;
        }
        cellEdges.resize(totalCellEdges);
        if (totalCellEdges > 0u) {
            std::memcpy(cellEdges.data(), r.ptr + r.pos, static_cast<size_t>(totalCellEdges) * 4u);
            r.pos += static_cast<size_t>(totalCellEdges) * 4u;
        }
    }

    uint8_t explicitMask = 0u;
    std::vector<uint32_t> reqV, reqS, reqC, selV, selS, selC;
    std::vector<HandleTarget> reqH;
    uint32_t nReqH = 0u;
    if (!r.u8v(explicitMask) || !r.u32Vec(reqV) || !r.u32Vec(reqS) || !r.u32Vec(reqC) ||
        !r.u32v(nReqH) || !r.canCount(nReqH, 5u)) {
        setLastError("Malformed SEP1 request arrays");
        return 0u;
    }
    reqH.resize(nReqH);
    for (uint32_t i = 0; i < nReqH; ++i) {
        if (!r.u32v(reqH[i].index) || !r.u8v(reqH[i].kind)) {
            setLastError("Malformed SEP1 handle array");
            return 0u;
        }
    }
    if (!r.u32Vec(selV) || !r.u32Vec(selS) || !r.u32Vec(selC) || r.pos != r.len) {
        setLastError("Malformed SEP1 selection arrays");
        return 0u;
    }

    const CageTopologyView topo{vertexCount, segEnds, segFlags, vertFreeFlags, cellOffsets, cellEdges};
    const ElemMode elemMode = static_cast<ElemMode>(elemModeRaw);
    const bool isPatchSurface = (flags & 1u) != 0u;
    const bool parentIsPatch  = (flags & 2u) != 0u;
    const bool morphLocked    = (flags & 4u) != 0u;
    const bool useSelection   = (flags & 8u) != 0u;
    const bool visibleOnly    = (flags & 16u) != 0u;
    const bool surfaceShaded  = (flags & 32u) != 0u;
    const bool ownerSelected  = (flags & 64u) != 0u;
    const bool roundOrInner   = (flags & 128u) != 0u;

    Status status = Status::Ok;
    uint32_t outFlags = 0u;
    std::string err;
    std::vector<uint32_t> outV, outS, outC;
    std::vector<HandleTarget> outZeroH;

    switch (op) {
    case 0u: { // Delete
        DeleteOpPlan plan{};
        status = planSplineDelete(topo, morphLocked, ownerSelected, elemMode, reqV, reqS, reqC, reqH, plan, &err);
        if (plan.clearComponentSelection) outFlags |= 8u;
        outV = std::move(plan.deleteVertices);
        outS = std::move(plan.deleteSegments);
        outZeroH = std::move(plan.zeroHandles);
        break;
    }
    case 1u: { // Tangents
        TangentOpPlan plan{};
        status = planSplineTangents(topo, subOp, reqV, reqH, plan, &err);
        outV = std::move(plan.vertices);
        break;
    }
    case 2u: { // TangentMenu (reqV = targetVerts, selV = chosenVerts, reqH/sel handles resolved first if passed)
        if (topo.segEnds.size() != topo.segFlags.size() || topo.vertFreeFlags.size() != topo.vertexCount) {
            status = Status::InvalidArgument;
            err = "Malformed spline topology";
            break;
        }
        const auto ms = classifyTangentMenu(topo, reqV, selV);
        if (ms.showHard)  outFlags |= 32u;
        if (ms.showSoft)  outFlags |= 64u;
        if (ms.showEqual) outFlags |= 128u;
        break;
    }
    case 3u: { // LineCut
        LineCutOpPlan plan{};
        status = planSplineLineCut(topo, morphLocked, isPatchSurface, ownerSelected, visibleOnly,
                                   surfaceShaded, useSelection, elemMode, (explicitMask & 2u) != 0u,
                                   reqS, selS, selC, plan, &err);
        if (plan.testDepth)         outFlags |= 2u;
        if (plan.hasSegmentsFilter) outFlags |= 256u;
        if (plan.hasCellsFilter)    outFlags |= 512u;
        outFlags |= (static_cast<uint32_t>(plan.postSelectMode) & 3u) << 10u;
        outS = std::move(plan.segments);
        outC = std::move(plan.cells);
        break;
    }
    case 4u: { // Bevel
        BevelOpPlan plan{};
        status = planSplineBevel(topo, morphLocked, !isPatchSurface, parentIsPatch, scalarParam, roundOrInner,
                                 (explicitMask & 1u) != 0u, reqV, (explicitMask & 2u) != 0u, reqS,
                                 selV, selS, selC, plan, &err);
        if (plan.curve) outFlags |= 1u;
        outV = std::move(plan.vertices);
        outS = std::move(plan.edges);
        break;
    }
    case 5u: { // Outline
        OutlineOpPlan plan{};
        status = planSplineOutline(topo, morphLocked, scalarParam, roundOrInner,
                                   (explicitMask & 2u) != 0u, reqS, selV, selS, selC, plan, &err);
        outS = std::move(plan.segments);
        break;
    }
    case 6u: { // Border
        BorderOpPlan plan{};
        status = planSplineBorder(topo, morphLocked, (explicitMask & 4u) != 0u, (subOp & 1u) != 0u, reqS, plan, &err);
        if (plan.clearSourceCells) outFlags |= 4u;
        if (plan.enabled)          outFlags |= 16u;
        outS = std::move(plan.segments);
        break;
    }
    default:
        setLastError("Unknown SEP1 op");
        return 0u;
    }

    U4oBinWriter w;
    w.tag("SEPO");
    w.u32v(static_cast<uint32_t>(status));
    w.u32v(outFlags);
    w.str(err);
    w.u32List(outV);
    w.u32List(outS);
    w.u32List(outC);
    w.u32v(static_cast<uint32_t>(outZeroH.size()));
    for (const auto& h : outZeroH) {
        w.u32v(h.index);
        w.u8v(h.kind);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_patch_remap_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::spline_ops;
    setLastError("");
    if (!ptr || bytes < 16u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid patchRemap input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    if (!r.tag("PMR1")) { setLastError("Malformed PMR1 header"); return 0u; }

    auto readLayout = [&](std::vector<CellLayoutRow>& out) -> bool {
        uint32_t n = 0u;
        if (!r.u32v(n) || !r.canCount(n, 12u)) return false;
        out.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t ec = 0u;
            if (!r.u32v(out[i].first) || !r.u32v(out[i].count) || !r.u32v(ec) || !r.canCount(ec, 4u)) return false;
            out[i].edges.resize(ec);
            for (uint32_t j = 0; j < ec; ++j) if (!r.str(out[i].edges[j])) return false;
        }
        return true;
    };

    std::vector<CellLayoutRow> from, to;
    uint32_t origCount = 0u;
    if (!readLayout(from) || !readLayout(to) || !r.u32v(origCount) || !r.canCount(origCount, 8u)) {
        setLastError("Malformed PMR1 payload");
        return 0u;
    }
    std::vector<EdgeOriginPair> origins(origCount);
    for (uint32_t i = 0; i < origCount; ++i) {
        if (!r.str(origins[i].newKey) || !r.str(origins[i].origKey)) {
            setLastError("Malformed PMR1 origins");
            return 0u;
        }
    }
    if (r.pos != r.len) { setLastError("Trailing bytes in PMR1"); return 0u; }

    const auto rows = planMaterialRemapRanges(from, to, origins);
    U4oBinWriter w;
    w.tag("PMRO");
    w.u32v(static_cast<uint32_t>(rows.size()));
    for (const auto& row : rows) {
        w.u32v(row.dstFirst);
        w.u32v(row.dstCount);
        w.u32v(row.srcFirst);
        w.u32v(row.copyLimit);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_mesh_edit_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::mesh_ops;
    setLastError("");
    if (!ptr || bytes < 8u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid meshEditPlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t subOp = 0u, flags = 0u, p1 = 0u, p2 = 0u;
    if (!r.tag("MEP1") || !r.u8v(subOp) || !r.u8v(flags) || !r.u8v(p1) || !r.u8v(p2) || subOp > 3u) {
        setLastError("Malformed MEP1 header");
        return 0u;
    }

    U4oBinWriter w;
    w.tag("MEPO");

    if (subOp == 0u) { // PlanEdit
        uint8_t opRaw = 0u, elemRaw = 0u, delRaw = 0u, argMask = 0u, argMask2 = 0u;
        uint32_t vCount = 0u, tCount = 0u;
        if (!r.u8v(opRaw) || !r.u8v(elemRaw) || !r.u8v(delRaw) || !r.u8v(argMask) || !r.u8v(argMask2) ||
            !r.u32v(vCount) || !r.u32v(tCount) || opRaw > 4u || elemRaw > 3u || delRaw > 3u) {
            setLastError("Malformed MEP1 PlanEdit header");
            return 0u;
        }
        MeshEditPlanRequest req{};
        req.op            = static_cast<MeshOp>(opRaw);
        req.isMesh        = (flags & 1u) != 0u;
        req.hasQuadPatch  = (flags & 2u) != 0u;
        req.morphLocked   = (flags & 4u) != 0u;
        req.ownerSelected = (flags & 8u) != 0u;
        req.useSelection  = (flags & 16u) != 0u;
        req.elemMode      = static_cast<ElemMode>(elemRaw);
        req.hasDeleteMode = (argMask & 1u) != 0u;
        req.deleteMode    = static_cast<ElemMode>(delRaw);
        req.vertexCount   = vCount;
        req.triangleCount = tCount;

        if (argMask & 2u) {
            req.hasEdgeArg = true;
            if (!r.strView(req.edgeArg)) { setLastError("Malformed MEP1 edgeArg"); return 0u; }
        }
        if (argMask & 4u) {
            req.hasFaceArg = true;
            if (!r.i64v(req.faceArg)) { setLastError("Malformed MEP1 faceArg"); return 0u; }
        }
        if (argMask & 8u) {
            req.hasVertexArg = true;
            if (!r.i64v(req.vertexArg)) { setLastError("Malformed MEP1 vertexArg"); return 0u; }
        }
        if (argMask & 16u) {
            req.hasTArg = true;
            if (!r.f64v(req.tArg)) { setLastError("Malformed MEP1 tArg"); return 0u; }
        }
        if (argMask & 32u) {
            req.hasBaryArg = true;
            if (!r.f64v(req.baryArg[0]) || !r.f64v(req.baryArg[1]) || !r.f64v(req.baryArg[2])) {
                setLastError("Malformed MEP1 baryArg");
                return 0u;
            }
        }
        std::vector<int64_t> exVerts, exFaces;
        std::vector<std::string_view> exEdges;
        if (argMask & 64u) {
            req.hasExplicitVerts = true;
            if (!r.i64Vec(exVerts)) { setLastError("Malformed MEP1 vertices"); return 0u; }
            req.explicitVerts = exVerts;
        }
        if (argMask & 128u) {
            req.hasExplicitEdges = true;
            uint32_t ne = 0u;
            if (!r.u32v(ne) || !r.canCount(ne, 4u)) { setLastError("Malformed MEP1 edges"); return 0u; }
            exEdges.resize(ne);
            for (uint32_t i = 0; i < ne; ++i) {
                if (!r.strView(exEdges[i])) { setLastError("Malformed MEP1 edge token"); return 0u; }
            }
            req.explicitEdges = exEdges;
        }
        if (argMask2 & 1u) {
            req.hasExplicitFaces = true;
            if (!r.i64Vec(exFaces)) { setLastError("Malformed MEP1 faces"); return 0u; }
            req.explicitFaces = exFaces;
        }
        if (r.pos != r.len) { setLastError("Trailing bytes in MEP1 PlanEdit"); return 0u; }

        MeshEditPlan plan{};
        std::string err;
        const Status st = planMeshEdit(req, plan, &err);
        uint32_t outFlags = 0u;
        if (plan.selectCreatedVertex) outFlags |= 1u;
        if (plan.useActiveSelection)  outFlags |= 2u;
        if (plan.hasEdge)             outFlags |= 4u;
        if (plan.hasFace)             outFlags |= 8u;
        if (plan.hasVertex)           outFlags |= 16u;
        outFlags |= (static_cast<uint32_t>(plan.effectiveDeleteMode) & 3u) << 8u;
        w.u32v(static_cast<uint32_t>(st));
        w.u32v(outFlags);
        w.str(err);
        w.u32v(plan.edge[0]); w.u32v(plan.edge[1]);
        w.u32v(plan.face);    w.u32v(plan.vertex);
        w.f64v(plan.t);
        w.f64v(plan.bary[0]); w.f64v(plan.bary[1]); w.f64v(plan.bary[2]);
        w.u32List(plan.vertices);
        w.u32v(static_cast<uint32_t>(plan.edges.size()));
        for (const auto& e : plan.edges) { w.u32v(e[0]); w.u32v(e[1]); }
        w.u32List(plan.faces);
        return storeBytesResult(std::move(w.data));
    }

    if (subOp == 1u) { // ValidateReplace
        uint32_t oldTri = 0u, newVFloats = 0u, newIdx = 0u, uvFloats = 0u;
        uint8_t valFlags = 0u;
        if (!r.u32v(oldTri) || !r.u32v(newVFloats) || !r.u32v(newIdx) || !r.u32v(uvFloats) || !r.u8v(valFlags)) {
            setLastError("Malformed MEP1 ValidateReplace header");
            return 0u;
        }
        MeshReplaceCheck chk{};
        chk.isMesh               = (flags & 1u) != 0u;
        chk.hasMorph             = (flags & 4u) != 0u;
        chk.hasSourceMesh        = (flags & 8u) != 0u;
        chk.hasMaskedMaterialTag = (flags & 32u) != 0u;
        chk.hasAuthoredUv        = (flags & 64u) != 0u;
        chk.oldTriangleCount     = oldTri;
        chk.newVertexFloatCount  = newVFloats;
        chk.newIndexCount        = newIdx;
        chk.uvFloatCount         = uvFloats;
        chk.allPositionsFinite   = (valFlags & 1u) != 0u;
        chk.allIndicesInRange    = (valFlags & 2u) != 0u;
        chk.hasSourceFaces       = (valFlags & 4u) != 0u;
        chk.hasUv                = (valFlags & 8u) != 0u;
        chk.allUvsFinite         = (valFlags & 16u) != 0u;

        std::vector<int32_t> sf;
        if (chk.hasSourceFaces) {
            uint32_t sfCount = 0u;
            if (!r.u32v(sfCount) || !r.canCount(sfCount, 4u)) {
                setLastError("Malformed MEP1 sourceFaces");
                return 0u;
            }
            sf.resize(sfCount);
            if (sfCount > 0u) {
                std::memcpy(sf.data(), r.ptr + r.pos, static_cast<size_t>(sfCount) * 4u);
                r.pos += static_cast<size_t>(sfCount) * 4u;
            }
            chk.sourceFaces = sf;
        }
        if (r.pos != r.len) { setLastError("Trailing bytes in MEP1 ValidateReplace"); return 0u; }

        std::string err;
        const Status st = validateMeshReplace(chk, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.u32v(0u);
        w.str(err);
        return storeBytesResult(std::move(w.data));
    }

    if (subOp == 3u) { // ValidateCreate (U11)
        std::string_view storage;
        double creaseDeg = 44.0, posScale = 1.0;
        uint32_t vLen = 0u, iLen = 0u;
        if (!r.strView(storage) || !r.f64v(creaseDeg) || !r.f64v(posScale) || !r.u32v(vLen) || !r.u32v(iLen)) {
            setLastError("Malformed MEP1 ValidateCreate header");
            return 0u;
        }
        const uint64_t needBytes = (static_cast<uint64_t>(vLen) + static_cast<uint64_t>(iLen)) * 8ull;
        if (needBytes > static_cast<uint64_t>(r.len - r.pos)) {
            setLastError("Truncated MEP1 ValidateCreate arrays");
            return 0u;
        }
        std::vector<double> verts(vLen), inds(iLen);
        if (vLen > 0u) {
            std::memcpy(verts.data(), r.ptr + r.pos, static_cast<size_t>(vLen) * 8u);
            r.pos += static_cast<size_t>(vLen) * 8u;
        }
        if (iLen > 0u) {
            std::memcpy(inds.data(), r.ptr + r.pos, static_cast<size_t>(iLen) * 8u);
            r.pos += static_cast<size_t>(iLen) * 8u;
        }
        if (r.pos != r.len) { setLastError("Trailing bytes in MEP1 ValidateCreate"); return 0u; }
        MeshCreateRequest req{};
        req.storage        = storage;
        req.hasCreaseAngle = (flags & 1u) != 0u;
        req.creaseAngleDeg = creaseDeg;
        req.verticesMm     = verts;
        req.indices        = inds;
        req.positionScale  = posScale;
        MeshCreatePlan plan{};
        std::string err;
        const Status st = validateMeshCreate(req, plan, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.u32v(static_cast<uint32_t>(plan.storage));
        w.u32v(plan.vertexCount);
        w.u32v(plan.triangleCount);
        w.f64v(plan.creaseAngleDeg);
        w.str(err);
        return storeBytesResult(std::move(w.data));
    }

    // subOp == 2u: RemapMasks
    uint32_t newTriCount = 0u, maskCount = 0u, oldWordStride = 0u;
    if (!r.u32v(newTriCount) || !r.u32v(maskCount) || !r.u32v(oldWordStride)) {
        setLastError("Malformed MEP1 RemapMasks header");
        return 0u;
    }
    const uint64_t totalOldWords = static_cast<uint64_t>(maskCount) * static_cast<uint64_t>(oldWordStride);
    if (!r.canCount(newTriCount, 4u) || totalOldWords > (r.len - r.pos) / 4u) {
        setLastError("Malformed MEP1 RemapMasks arrays");
        return 0u;
    }
    std::vector<int32_t> sf(newTriCount);
    if (newTriCount > 0u) {
        std::memcpy(sf.data(), r.ptr + r.pos, static_cast<size_t>(newTriCount) * 4u);
        r.pos += static_cast<size_t>(newTriCount) * 4u;
    }
    if (totalOldWords > (r.len - r.pos) / 4u) {
        setLastError("Truncated MEP1 RemapMasks words");
        return 0u;
    }
    std::vector<uint32_t> oldWords(static_cast<size_t>(totalOldWords));
    if (totalOldWords > 0u) {
        std::memcpy(oldWords.data(), r.ptr + r.pos, static_cast<size_t>(totalOldWords) * 4u);
        r.pos += static_cast<size_t>(totalOldWords) * 4u;
    }
    if (r.pos != r.len) { setLastError("Trailing bytes in MEP1 RemapMasks"); return 0u; }

    const uint32_t newWordStride = static_cast<uint32_t>((static_cast<uint64_t>(newTriCount) + 31ull) / 32ull);
    const uint64_t totalOutWords = static_cast<uint64_t>(maskCount) * static_cast<uint64_t>(newWordStride);
    if (totalOutWords * 4ull > 64ull * 1024ull * 1024ull) {
        setLastError("RemapMasks output exceeds memory limit");
        return 0u;
    }
    std::vector<uint32_t> outWords(static_cast<size_t>(totalOutWords), 0u);
    for (uint32_t m = 0; m < maskCount; ++m) {
        remapFaceBitsetMask(
            std::span<const uint32_t>(oldWords.data() + static_cast<size_t>(m) * oldWordStride, oldWordStride),
            sf,
            std::span<uint32_t>(outWords.data() + static_cast<size_t>(m) * newWordStride, newWordStride));
    }
    w.u32v(0u);
    w.u32v(0u);
    w.str("");
    w.u32v(newWordStride);
    w.u32List(outWords);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::clearance;
    setLastError("");
    if (!ptr || bytes < 64u || !validInputBytes(ptr, bytes)) {
        setLastError("Invalid clearancePlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t modeRaw = 0u, flags = 0u, p1 = 0u, p2 = 0u;
    ClearanceQueryOptions in{};
    if (!r.tag("CLP2") || !r.u8v(modeRaw) || !r.u8v(flags) || !r.u8v(p1) || !r.u8v(p2) || modeRaw > 4u ||
        !r.f64v(in.direction.x) || !r.f64v(in.direction.y) || !r.f64v(in.direction.z) ||
        !r.f64v(in.travelMin) || !r.f64v(in.travelMax) || !r.f64v(in.clearanceMargin) || !r.f64v(in.tolerance)) {
        setLastError("Malformed CLP2 header");
        return 0u;
    }
    in.mode          = static_cast<QueryMode>(modeRaw);
    in.hasDirection  = (flags & 1u) != 0u;
    in.hasSweep      = (flags & 2u) != 0u;
    in.sameSingleton = (flags & 4u) != 0u;

    uint32_t nExId = 0u, nExPair = 0u, nExRaw = 0u;
    if (!r.u32v(nExId) || !r.canCount(nExId, 4u)) { setLastError("Malformed CLP2 excludedIds"); return 0u; }
    in.excludedIds.resize(nExId);
    for (uint32_t i = 0; i < nExId; ++i) if (!r.str(in.excludedIds[i])) { setLastError("Malformed CLP2 id"); return 0u; }
    if (!r.u32v(nExPair) || !r.canCount(nExPair, 8u)) { setLastError("Malformed CLP2 excludedPairs"); return 0u; }
    in.excludedPairTuples.resize(nExPair);
    for (uint32_t i = 0; i < nExPair; ++i) {
        if (!r.str(in.excludedPairTuples[i].first) || !r.str(in.excludedPairTuples[i].second)) {
            setLastError("Malformed CLP2 pair");
            return 0u;
        }
    }
    if (!r.u32v(nExRaw) || !r.canCount(nExRaw, 4u)) { setLastError("Malformed CLP2 raw pairs"); return 0u; }
    in.excludedPairRaw.resize(nExRaw);
    for (uint32_t i = 0; i < nExRaw; ++i) if (!r.str(in.excludedPairRaw[i])) { setLastError("Malformed CLP2 raw pair"); return 0u; }

    struct BoxInput { Mat4d worldMm; Vec3d mn; Vec3d mx; };
    auto readBoxes = [&](std::vector<BoxInput>& out) -> bool {
        uint32_t n = 0u;
        if (!r.u32v(n) || !r.canCount(n, 176u)) return false;
        out.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
            for (int k = 0; k < 16; ++k) if (!r.f64v(out[i].worldMm.m[k])) return false;
            if (!r.f64v(out[i].mn.x) || !r.f64v(out[i].mn.y) || !r.f64v(out[i].mn.z) ||
                !r.f64v(out[i].mx.x) || !r.f64v(out[i].mx.y) || !r.f64v(out[i].mx.z)) return false;
        }
        return true;
    };
    std::vector<BoxInput> boxesA, boxesB;
    if (!readBoxes(boxesA) || !readBoxes(boxesB) || r.pos != r.len) {
        setLastError("Malformed CLP2 boxes");
        return 0u;
    }

    ClearanceQueryPlan plan{};
    std::string err;
    const auto st = planClearanceQuery(in, plan, &err);
    ProjectionInterval ivA{}, ivB{};
    if (st == QueryPlanStatus::Ok && plan.hasDirection) {
        for (const auto& b : boxesA) projectControlBox(plan.unitDirection, b.worldMm, b.mn, b.mx, ivA);
        for (const auto& b : boxesB) projectControlBox(plan.unitDirection, b.worldMm, b.mn, b.mx, ivB);
    }

    uint8_t outFlags = 0u;
    if (plan.hasDirection) outFlags |= 1u;
    if (plan.wantSweep)    outFlags |= 2u;
    if (plan.needSurfaces) outFlags |= 4u;
    if (!ivA.empty())      outFlags |= 8u;
    if (!ivB.empty())      outFlags |= 16u;

    U4oBinWriter w;
    w.tag("CLPO");
    w.u32v(static_cast<uint32_t>(st));
    w.u8v(static_cast<uint8_t>(plan.resolvedMode));
    w.u8v(outFlags);
    w.str(err);
    w.f64v(plan.unitDirection.x); w.f64v(plan.unitDirection.y); w.f64v(plan.unitDirection.z);
    for (int k = 0; k < 16; ++k) w.f64v(plan.projectionMat.m[k]);
    w.f64v(plan.travelMin); w.f64v(plan.travelMax);
    w.f64v(plan.clearanceMargin); w.f64v(plan.tolerance);
    w.f64v(ivA.min); w.f64v(ivA.max);
    w.f64v(ivB.min); w.f64v(ivB.max);
    w.u32v(static_cast<uint32_t>(plan.excludedIds.size()));
    for (const auto& s : plan.excludedIds) w.str(s);
    w.u32v(static_cast<uint32_t>(plan.excludedPairs.size()));
    for (const auto& s : plan.excludedPairs) w.str(s);
    return storeBytesResult(std::move(w.data));
}
