#include "frame_wasm_abi.hpp"
#include "core/expansion_budget.hpp"
#include "core/pure_math.hpp"

#include "editor/ungroup.hpp"
#include "core/ui_controls.hpp"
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
#include "editor/gesture_session.hpp"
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
#include "geometry/procedural_plants.hpp"
#include "io/extra_io.hpp"
#include "io/hash_codec.hpp"
#include "io/html_player_pack.hpp"
#include "io/mesh_io.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <new>
#include <string>
#include <type_traits>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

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
        reinterpret_cast<uintptr_t>(data) % alignof(u32) || !readableRange(data, count, sizeof(u32))) return 0;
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

// Command service tickets live on WasmDocumentSession::bus.service (wasm_document_api.cpp).

static std::optional<Guid128> readHashId(const u8* data, bool allowUpperCase = false) {
    const std::string_view id(reinterpret_cast<const char*>(data), 32);
    return Guid128::fromHex(id, allowUpperCase);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_valid_camera_v1(const uint8_t* data, uint32_t bytes) {
    std::array<f64, 27> values;
    if (!data || bytes > sizeof(values) || bytes % sizeof(f64) || !readableRange(data, bytes)) return 0;
    std::memcpy(values.data(), data, bytes);
    return validCameraRecord({values.data(), bytes / sizeof(f64)});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_empty_perspective_v1(uint8_t* out, uint32_t bytes) {
    if (!out || bytes != sizeof(kEmptyPerspective) || !readableRange(out, bytes)) return 0;
    std::memcpy(out, kEmptyPerspective.data(), bytes);
    return bytes;
}

// Precompute every header and owner sequence once. A one-based index
// selects a field descriptor. Trailing zeros complete each fixed row.
namespace {
struct HashLayout {
    std::array<u8, 4 + hash::K::ownerFields.size() + hash::K::materialFields.size() +
                       hash::K::assetFields.size() + hash::K::tagFields.size()> groups{};
    std::array<u8, 10> slots{};
    std::array<u8, 10> types{};
    std::array<u8, 4 * 4 + 64 * 6> rows{};
};
constexpr auto kHashLayout = [] {
    HashLayout table{};
    size_t count = 0, cursor = 0;
    const auto group = [&](const auto& fields) {
        table.groups[cursor++] = static_cast<u8>(fields.size());
        for (const auto& key : fields) table.groups[cursor++] = hash::K::keySlot(key);
    };
    group(hash::K::ownerFields);
    group(hash::K::materialFields);
    group(hash::K::assetFields);
    group(hash::K::tagFields);
    const auto describe = [&](auto, Guid128 key, hash::RecordType type) {
        table.slots[count] = hash::K::keySlot(key);
        table.types[count++] = static_cast<u8>(type);
    };
    hash::writeDocumentHeader(true, true, describe);
    hash::writeOwnerFields(63, describe);
    const auto append = [&](auto, Guid128 key, hash::RecordType) {
        size_t i = 0;
        const u8 slot = hash::K::keySlot(key);
        while (table.slots[i] != slot) ++i;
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

// One startup query, then the key dictionary, address groups, descriptors and row plans.
FRAME_WASM_EXPORT u32 frame_wasm_hash_layout_v4(u8* out, u32 bytes) {
    constexpr auto& table = kHashLayout;
    constexpr u32 size = [] {
        size_t n = 2 + kHashLayout.groups.size() + kHashLayout.slots.size() * 2 + kHashLayout.rows.size();
        for (const auto& key : hash::K::canonicalKeys) n += 1 + key.name.size() + 32;
        return static_cast<u32>(n);
    }();
    if (!out && !bytes) return size;
    if (bytes != size || !readableRange(out, bytes)) return 0;
    *out++ = static_cast<u8>(hash::K::canonicalKeys.size());
    *out++ = static_cast<u8>(table.slots.size());
    for (const auto& key : hash::K::canonicalKeys) {
        *out++ = static_cast<u8>(key.name.size());
        std::memcpy(out, key.name.data(), key.name.size());
        out += key.name.size();
        key.id.toHex(std::span<char, 32>(reinterpret_cast<char*>(out), 32));
        out += 32;
    }
    std::memcpy(out, table.groups.data(), table.groups.size());
    out += table.groups.size();
    for (size_t i = 0; i < table.slots.size(); ++i) {
        *out++ = table.slots[i];
        *out++ = table.types[i];
    }
    std::memcpy(out, table.rows.data(), table.rows.size());
    return bytes;
}

// A list of key slots or one explicit field id, then ASCII owner ids.
// Expand backwards so a row cannot overwrite an unread owner.
FRAME_WASM_EXPORT u32 frame_wasm_hash_addresses_v1(u8* data, u32 count, u32 columns) {
    const u32 prefix = columns ? columns : 32;
    const u32 width = columns ? columns : 1;
    if (!count || !readableRange(data, prefix) || !readableRange(data + prefix, u64(count) * width, 32)) return 0;
    Guid128 single;
    if (!columns) {
        const auto field = readHashId(data);
        if (!field) return 0;
        single = *field;
    }
    for (u32 j = 0; j < columns; ++j) if (data[j] >= hash::K::canonicalKeys.size()) return 0;
    auto* owners = data + prefix;
    for (u32 i = count; i-- > 0;) {
        const auto owner = readHashId(owners + 32 * i);
        if (!owner) return 0;
        auto* row = reinterpret_cast<char*>(owners) + 32 * i * width;
        for (u32 j = 0; j < width; ++j)
            hash::address(*owner, columns ? hash::K::canonicalKeys[data[j]].id : single).toHex(std::span<char, 32>(row + 32 * j, 32));
    }
    return count;
}

// Optional generated material: Float64 parameters, then the UTF-8 name.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_write_plan_v1(uint32_t display, uint32_t rescale,
    const uint8_t* data, uint32_t count, uint32_t nameSize, uint32_t flags) {
    const u32 units = hash::writeUnits(display, rescale);
    if (!data && !count && !nameSize && !flags) return units;
    const u64 bytes = u64(count) * sizeof(f64) + nameSize;
    if (!data || (flags & ~7u) || !readableRange(data, bytes, 1u, alignof(f64))) return UINT32_MAX;
    const auto* values = reinterpret_cast<const f64*>(data);
    const std::string_view name(reinterpret_cast<const char*>(values + count), nameSize);
    const bool omit = MaterialRecord::omitGeneratedDefault(name, {values, count}, flags & 1, flags & 2, flags & 4);
    return units | (u32(omit) << 1);
}

// Rows contain type, flags, parent/matrix/pivot presence, prefix length
// and eight ASCII bytes. Only present matrices follow the aligned table.
// An explicit pivot needs one bit regardless of its value.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_owner_fields_v2(uint8_t* data, uint32_t bytes, uint32_t count) {
    constexpr uint32_t stride = 12;
    if (!data || !count || count > (UINT32_MAX - 7u) / stride) return 0;
    uint32_t cursor = (count * stride + 7u) & ~7u;
    constexpr uint32_t width = 12u * sizeof(f64);
    if (bytes < cursor || bytes > cursor + u64(count) * width || !readableRange(data, bytes)) return 0;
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
// Browser file offsets cross this boundary as exact JS numbers.
constexpr u64 kExactHashOffset = (u64{1} << std::numeric_limits<f64>::digits) - 1;

// One page of headers. The last payload may extend beyond this page.
// Return numeric descriptors and a single contiguous ASCII id column.
FRAME_WASM_EXPORT u32 frame_wasm_hash_headers_v1(const u8* data, u32 bytes, u64 remaining, f64* out) {
    const u32 capacity = bytes / hash::kHeaderBytes;
    if (!capacity || !readableRange(data, bytes) || !readableRange(out, capacity, 48, alignof(f64)) ||
        remaining > kExactHashOffset) {
        setLastError("Truncated HASH header");
        return 0;
    }
    auto* ids = reinterpret_cast<char*>(out + 2 * capacity);
    u32 count = 0;
    std::span<const u8> page(data, bytes);
    while (page.size() >= hash::kHeaderBytes) {
        hash::HashHeader row;
        if (const char* reason = hash::readHashHeader(page, remaining, row)) {
            setLastError(reason);
            return 0;
        }
        out[count * 2] = static_cast<f64>(row.length);
        out[count * 2 + 1] = row.encoding | (static_cast<u32>(row.unsupported) << 16);
        row.id.toHex(std::span<char, 32>(ids + count * 32, 32));
        ++count;
        const u64 step = hash::kHeaderBytes + row.length;
        if (step >= page.size()) break;
        remaining -= step;
        page = page.subspan(static_cast<size_t>(step));
    }
    return count;
}

// The request starts with 32 ASCII id bytes. Optional (length, flags)
// pairs begin at 48 so that a table can be written in place at byte 42.
FRAME_WASM_EXPORT u32 frame_wasm_hash_prefix_v1(u8* data, u32 count, u32 encoding, u64 length, u32 blockBytes) {
    const u64 bytes = count ? 48 + u64(count) * sizeof(hash::HashChunk) : 32;
    if (encoding > UINT16_MAX || length > kExactHashOffset ||
        !readableRange(data, bytes, 1, alignof(hash::HashChunk))) return 0;
    const auto id = readHashId(data);
    if (!id) return 0;
    const auto* parts = count ? reinterpret_cast<const hash::HashChunk*>(data + 48) : nullptr;
    return static_cast<u32>(hash::writeHashPrefix({data, static_cast<size_t>(bytes)}, *id, static_cast<u16>(encoding),
                                                 length, blockBytes, {parts, count}));
}

// A probe with no entries validates the fixed table header before the host
// requests any rows. Subsequent calls consume only the requested table window.
FRAME_WASM_EXPORT u32 frame_wasm_hash_blocks_v1(u32 encoding, u64 length, const u8* head, u64 first,
                                                u64 at, u32 count, f64* out) {
    const auto fail = [](const char* message) { setLastError(message); return 0u; };
    const auto type = static_cast<hash::RecordType>(encoding & 255u);
    const u32 width = hash::typeWidth(type);
    if (!width || length > kExactHashOffset || !readableRange(out, 4 + u64(count) * 5, sizeof(f64), alignof(f64)))
        return fail("Invalid HASH block window");
    hash::HashChunkTable table{length, hash::kChunkBytes, 0};
    u64 total = hash::hashBlockCount(length, table.blockBytes);
    const u8* entry = nullptr;
    if (encoding & hash::kFlagChunked) {
        if (!readableRange(head, sizeof(table) + u64(count) * sizeof(hash::HashChunk))) return fail("Truncated HASH chunk header");
        if (const char* reason = hash::readHashChunkTable({head, sizeof(table)}, type, length, kExactHashOffset, table)) return fail(reason);
        total = table.count;
        entry = head + sizeof(table);
        if (!first) at = table.bytes();
    } else if (length % width) return fail("Invalid HASH typed length");
    if (first > total || count > total - first || at > length) return fail("Invalid HASH chunk table");
    out[0] = static_cast<f64>(table.rawBytes);
    out[1] = table.blockBytes;
    out[2] = static_cast<f64>(total);
    for (u32 i = 0; i < count; ++i) {
        const u64 rawAt = (first + i) * table.blockBytes;
        const auto bytes = static_cast<u32>(table.rawLength(first + i));
        hash::HashChunk chunk{bytes, 0};
        if (entry) {
            if (const char* reason = hash::readHashChunk(entry, type, bytes, length - at, chunk)) return fail(reason);
            entry += sizeof(chunk);
        }
        auto* row = out + 4 + i * 5;
        row[0] = static_cast<f64>(at);
        row[1] = chunk.storedBytes;
        row[2] = chunk.flags;
        row[3] = static_cast<f64>(rawAt);
        row[4] = bytes;
        at += chunk.storedBytes;
    }
    if (first + count == total && at != length) return fail("Trailing HASH chunk bytes");
    out[3] = static_cast<f64>(at);
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_records_v2(uint8_t* data, uint32_t bytes) {
    setLastError("");
    if (!data || !bytes || !readableRange(data, bytes)) {
        setLastError("Invalid HASH metadata buffer range");
        return 0;
    }
    std::vector<u8> out;
    // Each compact metadata record uses at most its 36-byte input
    // header and uint16 payload. Only the output vector owns this copy.
    if (!ExpansionBudget{ExpansionBudget::remainingBytes()}.reserve(out, bytes)) {
        setLastError("Insufficient storage for HASH metadata");
        return 0;
    }
    // Replace consumed input with the wire type and stored length of each row.
    u8* meta = data;
    while (bytes) {
        const size_t start = out.size();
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
        const auto stored = static_cast<u16>(out.size() - start - hash::kHeaderBytes);
        std::memcpy(meta, out.data() + start, sizeof(u16));
        std::memcpy(meta + 2, &stored, sizeof(stored));
        meta += 4;
        data += 36u + length;
        bytes -= 36u + length;
    }
    return storeBytesResult(std::move(out));
}

// Mode 0 packs canonical HASH ids. Editor GUIDs (1) may contain uppercase.
// Mode 2 expands the binary prefix into lowercase text, including digest bytes.
// Mode 3 borrows the module's scalar scratch. No heap operation may detach
// an outer WASM view while a host writes one GUID into a packed record.
FRAME_WASM_EXPORT u32 frame_wasm_hash_ids_v1(u8* data, u32 bytes, u32 mode) {
    if (mode == 3 && !data && !bytes) {
        static u8 scalar[32];
        return static_cast<u32>(reinterpret_cast<uintptr_t>(scalar));
    }
    if (!data || !bytes || !readableRange(data, bytes)) return 0;
    if (mode == 2) {
        if (bytes % 2) return 0;
        for (u32 i = bytes / 2; i-- > 0;)
            frame::detail::writeHexByte(data[i], reinterpret_cast<char*>(data + i * 2));
        return bytes;
    }
    if (mode > 1 || bytes % 32) return 0;
    const bool ok = hash::writeOwnerIds({data, bytes / 2}, bytes / 32, [&](size_t i) {
        return readHashId(data + i * 32, mode == 1);
    });
    return ok ? bytes / 2 : 0;
}

namespace {
editor::solo::SoloState documentSolo;
} // namespace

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
           readableRange(words, count, sizeof(double));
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
        pushU8(static_cast<u8>(sp.kind));
        pushU8(0u);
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
            const bool cameraEnvironment = sp.type == editor::creation::ObjectType::Render && d.key == "environment";
            pushU8(kindCode);
            // Bit 0 holds a Boolean. Bit 1 adds the omitted SPL1 string after the creation default.
            pushU8((d.boolVal ? 1u : 0u) | (cameraEnvironment ? 2u : 0u));
            pushU16(static_cast<u16>(d.key.size()));
            pushStr(d.key);
            if (kindCode == 0u) {
                pushF64(d.numVal);
            } else if (kindCode == 2u || kindCode == 3u) {
                pushU16(static_cast<u16>(d.strVal.size()));
                pushStr(d.strVal);
                if (cameraEnvironment) {
                    pushU16(static_cast<u16>(hash::kOmittedCameraEnvironment.size()));
                    pushStr(hash::kOmittedCameraEnvironment);
                }
            }
        }
    }
    // Existing session names are not additional creatable objects.
    using K = EntityKind;
    static constexpr struct { std::string_view key; K kind; } aliases[]{
        {"plane", K::Mesh}, {"beveledbox", K::Mesh}, {"point", K::Light},
        {"cone", K::ParamSolid}, {"torus", K::ParamSolid}, {"pyramid", K::ParamSolid},
        {"prism", K::ParamSolid}, {"bearing", K::ParamSolid},
        {"line", K::ParamSpline}, {"rectangle", K::ParamSpline}, {"arc", K::ParamSpline},
        {"ngon", K::ParamSpline}, {"star", K::ParamSpline}
    };
    pushU16(static_cast<u16>(std::size(aliases)));
    for (const auto& a : aliases) {
        pushU8(static_cast<u8>(a.kind));
        pushU8(static_cast<u8>(a.key.size()));
        pushStr(a.key);
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plan_creation_placement_v1(
    const uint8_t* data, u32 bytes, double* outFrames24, uint32_t* outFlags) {
    if (!data || bytes != 304u || !readableRange(data, 304u) ||
        !positionSpan(outFrames24, 24u) || !outFlags ||
        (reinterpret_cast<uintptr_t>(outFlags) % alignof(u32)) != 0 ||
        !readableRange(outFlags, sizeof(u32))) {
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

// Scalar host calls borrow their result only until the next synchronous read.
FRAME_WASM_EXPORT const double* frame_wasm_axis_rotation_v1(
    double x, double y, double z, double radians, double px, double py, double pz) {
    static Mat4d out;
    out = Mat4d::rotationAbout({x, y, z}, radians, {px, py, pz});
    return out.m;
}

FRAME_WASM_EXPORT const double* frame_wasm_matrix_product_v1(
    double a0, double a1, double a2, double a3, double a4, double a5, double a6, double a7,
    double a8, double a9, double a10, double a11, double a12, double a13, double a14, double a15,
    double b0, double b1, double b2, double b3, double b4, double b5, double b6, double b7,
    double b8, double b9, double b10, double b11, double b12, double b13, double b14, double b15) {
    static Mat4d out;
    const Mat4d a{{a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15}};
    const Mat4d b{{b0,b1,b2,b3,b4,b5,b6,b7,b8,b9,b10,b11,b12,b13,b14,b15}};
    out = Mat4d::mul(a, b);
    return out.m;
}

FRAME_WASM_EXPORT const Vec3d* frame_wasm_transform_point_v1(
    double a0, double a1, double a2, double b0, double b1, double b2,
    double c0, double c1, double c2, double t0, double t1, double t2,
    double x, double y, double z, double w) {
    static Vec3d out;
    const Mat4d m{{a0,a1,a2,0,b0,b1,b2,0,c0,c1,c2,0,t0,t1,t2,1}};
    out = m.transformVector({x, y, z}) + m.translationVec() * w;
    return &out;
}

FRAME_WASM_EXPORT double frame_wasm_determinant_v1(
    double a0, double a1, double a2, double b0, double b1, double b2,
    double c0, double c1, double c2) {
    return Mat4d{{a0,a1,a2,0,b0,b1,b2,0,c0,c1,c2,0,0,0,0,1}}.determinant3x3();
}

FRAME_WASM_EXPORT double frame_wasm_dot_v1(double ax, double ay, double az, double bx, double by, double bz) {
    return dot(Vec3d{ax, ay, az}, Vec3d{bx, by, bz});
}

FRAME_WASM_EXPORT const Vec3d* frame_wasm_vector_v1(
    u32 mode, double ax, double ay, double az, double bx, double by, double bz) {
    static Vec3d out;
    const Vec3d a{ax, ay, az}, b{bx, by, bz};
    switch (mode) {
        case 0: out = a + b; break;
        case 1: out = a - b; break;
        case 2: out = a * bx; break;
        case 3: out = cross(a, b); break;
        case 4: {
            const double norm = std::hypot(ax, ay, az);
            out = norm == 0 ? a : Vec3d{ax / norm, ay / norm, az / norm};
            break;
        }
        default: return nullptr;
    }
    return &out;
}

FRAME_WASM_EXPORT u32 frame_wasm_values_equal_v1(const double* words, u32 count, double tolerance) {
    if (!words || !readableRange(words, u64(count) * 2, sizeof(double), alignof(double))) return 0;
    return frame::valuesEqual({words, count}, {words + count, count}, tolerance);
}

FRAME_WASM_EXPORT double frame_wasm_roundoff_tolerance_v1(const double* values, uint32_t count) {
    if (count == 0u) return 0.0;
    if (!values || count > UINT32_MAX / sizeof(double) ||
        reinterpret_cast<uintptr_t>(values) % alignof(double) != 0u ||
        !readableRange(values, count, sizeof(double))) {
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
        !readableRange(packet, sizeof(CoordPoseRequest))) {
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
        !readableRange(packet, sizeof(TransformDeltaRequest))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    WorldDelta delta{};
    const auto st = buildTransformDelta(*static_cast<const TransformDeltaRequest*>(packet), mode == 1u, delta);
    if (st == Status::Ok) std::memcpy(packet, &delta, sizeof(delta));
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_apply_object_delta_v1(
    const void* header, editor::transform::ObjectDeltaRow* rows, uint32_t rowCount) {
    using namespace editor::transform;
    if (!header || reinterpret_cast<uintptr_t>(header) % alignof(ObjectDeltaHeader) != 0u ||
        !readableRange(header, sizeof(ObjectDeltaHeader))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (rowCount > 0u) {
        if (!rows || rowCount > UINT32_MAX / sizeof(ObjectDeltaRow) ||
            reinterpret_cast<uintptr_t>(rows) % alignof(ObjectDeltaRow) != 0u ||
            !readableRange(rows, rowCount, sizeof(ObjectDeltaRow))) {
            return static_cast<uint32_t>(Status::InvalidInput);
        }
    }
    ObjectDeltaHeader hdr{};
    std::memcpy(&hdr, header, sizeof(hdr));
    return static_cast<uint32_t>(planObjectDelta({rows, rowCount}, hdr));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_auto_pivot_v1(
    void* header, editor::transform::AutoPivotRow* roots, uint32_t rootCount) {
    using namespace editor::transform;
    if (!header || reinterpret_cast<uintptr_t>(header) % alignof(AutoPivotHeader) != 0u ||
        !readableRange(header, sizeof(AutoPivotHeader))) {
        return static_cast<uint32_t>(Status::InvalidInput);
    }
    if (rootCount > 0u && (!roots || rootCount > UINT32_MAX / sizeof(AutoPivotRow) ||
        reinterpret_cast<uintptr_t>(roots) % alignof(AutoPivotRow) != 0u ||
        !readableRange(roots, rootCount, sizeof(AutoPivotRow)))) {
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
        !readableRange(rows, count, sizeof(Row))) {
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
        !readableRange(ptr, sizeof(State))) {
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
            !readableRange(ptr, utf16Len, sizeof(uint16_t))) {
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
                           !readableRange(outFailedIndex, sizeof(uint32_t)))) {
        return static_cast<uint32_t>(editor::fields::FieldStatus::InvalidArgument);
    }
    if (count == 0u || count > UINT32_MAX / sizeof(Row)) {
        if (outFailedIndex) *outFailedIndex = 0u;
        return static_cast<uint32_t>(editor::fields::FieldStatus::BatchLimitExceeded);
    }
    if (!rowsPtr || (reinterpret_cast<uintptr_t>(rowsPtr) % alignof(Row)) != 0u ||
        !readableRange(rowsPtr, count, sizeof(Row))) {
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
    if (fvLen > 0u && (!fvPtr || !readableRange(fvPtr, fvLen))) {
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

// One call per read or edit. Retain neither text nor scene IDs on this side.
// References are offsets into the original string, including unpaired UTF-16 units.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_v1(uint32_t op, const uint16_t* data, uint32_t length,
        uint32_t argLength, uint32_t start, uint32_t end, uint32_t inserted) {
    setLastError("");
    if (op > 3 || !data || (reinterpret_cast<uintptr_t>(data) & 1u) ||
        static_cast<u64>(length) + argLength > UINT32_MAX / sizeof(u16) ||
        !readableRange(data, (length + argLength) * sizeof(u16))) {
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

    if (fvLen == 0u || !fvPtr || !readableRange(fvPtr, fvLen)) {
        return failObj("Invalid author transform buffer");
    }
    hash::FrameValue req{};
    std::string err;
    ExpansionBudget storage{ExpansionBudget::remainingBytes()};
    if (!hash::decodeFrameValue({fvPtr, fvLen}, req, storage, &err) || req.kind != hash::FrameValue::Kind::Object) {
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

// A common translation cannot change an extent. Subtract the anchor before
// multiplying to retain the relative displacement at a large world origin.
FRAME_WASM_EXPORT u32 frame_wasm_measure_relative_v1(void* data, u32 count, u32 previous) {
    using Packed = std::array<f64,12>;
    const u64 bytes = sizeof(Mat4d) + u64(count) * (sizeof(Mat4d) + (previous ? sizeof(Packed) : 0));
    if (!data || !count || previous > 1 || bytes > UINT32_MAX ||
        !readableRange(data, size_t(bytes), 1, alignof(Mat4d))) return 0;
    Mat4d basis = *static_cast<const Mat4d*>(data);
    basis.m[12] = basis.m[13] = basis.m[14] = 0.;
    auto* rows = static_cast<Mat4d*>(data)+1;
    const Vec3d origin = rows[0].translationVec();
    const auto* old = reinterpret_cast<const Packed*>(rows+count);
    auto* out = reinterpret_cast<std::byte*>(rows);
    bool same = previous;
    for (u32 i = 0; i < count; ++i) {
        auto m = rows[i];
        m.m[12] -= origin.x;
        m.m[13] -= origin.y;
        m.m[14] -= origin.z;
        const auto v = Mat4d::mulAffine(basis,m).packedAffine();
        same = same && old[i] == v;
        std::memcpy(out + i*sizeof(Packed), &v, sizeof(v));
    }
    return same ? 2 : 1;
}

// The first matrix is replaced by the exact and provisional bounds and
// a count of compact 80-byte dispatch records. Vertex data stays on the GPU.
FRAME_WASM_EXPORT u32 frame_wasm_measure_geometry_v1(void* data, u32 count, u32 scope) {
    using namespace editor;
    using Copy = clearance::ProjectionCopy;
    static_assert(sizeof(GeometryExtent) == 184 && sizeof(Copy) == 40 && sizeof(ExtentDispatch) == 80 &&
                  sizeof(ExtentPlan) <= sizeof(Mat4d) && offsetof(ExtentPlan, count) == 96);
    if (!count || !data || scope > u32(ExtentMode::Direction)) return 0;
    const auto mode = ExtentMode(scope);
    const u32 projected = mode == ExtentMode::Direction ? count : 0;
    const u64 bytes = sizeof(Mat4d) + u64(count) * sizeof(GeometryExtent) + u64(projected) * sizeof(Copy);
    if (bytes > UINT32_MAX || !readableRange(data, size_t(bytes), 1, alignof(GeometryExtent))) return 0;
    const auto* basis = static_cast<const Mat4d*>(data);
    auto* rows = reinterpret_cast<GeometryExtent*>(static_cast<Mat4d*>(data) + 1);
    auto* copies = reinterpret_cast<Copy*>(rows + count);
    ExtentPlan plan;
    if (!planExtents(*basis, {rows,count}, mode, {copies,projected}, plan)) return 0;
    std::memcpy(data, &plan, sizeof(plan));
    return 1;
}

// One span per occurrence, with offsets into a shared Float32 point table.
// Replace the first row with the result only after reading every span.
FRAME_WASM_EXPORT u32 frame_wasm_measure_points_v1(void* data, u32 count, u32 points) {
    struct Span { Mat4d frame; u32 first, size; };
    static_assert(sizeof(Span) == 136 && sizeof(Vec3f) == 12 && sizeof(editor::PointBounds) == 48);
    const u64 bytes = u64(count) * sizeof(Span) + u64(points) * sizeof(Vec3f);
    if (!data || !count || !points || bytes > UINT32_MAX || uintptr_t(data) % alignof(Span) ||
        !readableRange(data, size_t(bytes))) return 0;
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
        !readableRange(rows, count, sizeof(Row))) return 0;
    return editor::inspectGroups({rows, count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_change_parent_v1(editor::ParentFrame* rows, uint32_t from, uint32_t to) {
    using namespace frame::editor;
    static_assert(sizeof(ParentFrame) == 104 && sizeof(ParentChange) == 104);
    constexpr auto maxCount = (UINT32_MAX - sizeof(ParentChange)) / sizeof(ParentFrame);
    if (!rows || !from || from > maxCount || to > maxCount - from ||
        reinterpret_cast<uintptr_t>(rows) % alignof(ParentFrame) ||
        !readableRange(rows, (from + to) * sizeof(ParentFrame) + sizeof(ParentChange))) return 0;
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
        !readableRange(memory, count, stride)) return 0;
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
        reinterpret_cast<uintptr_t>(rows) % alignof(size_t) || !readableRange(rows, total, sizeof(size_t)))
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
        !readableRange(writes, count, stride)) return 0;
    auto* inverse = reinterpret_cast<editor::RowPlacement*>(writes + count);
    return editor::writeRowOrder({writes, count}, {inverse, count}, capacity);
}

// Rows are caller-owned scratch. Reject the whole graph before any edit.
FRAME_WASM_EXPORT uint32_t frame_wasm_freeze_targets_v1(editor::TargetFreeze* rows, uint32_t count) {
    static_assert(sizeof(editor::TargetFreeze) == 39 * sizeof(double));
    if (!rows || !count || count > UINT32_MAX / sizeof(*rows) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::TargetFreeze) ||
        !readableRange(rows, count, sizeof(*rows))) return 0;
    for (uint32_t i = 0; i < count; ++i)
        if (!editor::freezeTargetLocal(rows[i])) return 0;
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_write_instance_v1(editor::InstanceBinding* edit, uint32_t inverse) {
    static_assert(sizeof(editor::InstanceBinding) == 48 && sizeof(Guid128) == 16);
    if (!edit || inverse > 1 || reinterpret_cast<uintptr_t>(edit) % alignof(editor::InstanceBinding) ||
        !readableRange(edit, 64)) return 0;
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
        !readableRange(rows, count, sizeof(*rows))) return 0;
    return editor::validReplicaLinks({rows, count});
}

static bool validTargetRows(editor::TargetRow* rows, uint32_t count) {
    static_assert(sizeof(editor::TargetRow) == 16);
    return rows && count && count <= UINT32_MAX / sizeof(*rows) &&
           reinterpret_cast<uintptr_t>(rows) % alignof(editor::TargetRow) == 0 &&
           readableRange(rows, count, sizeof(*rows));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_camera_transfer_v1(uint32_t state, uint32_t flags) {
    editor::CameraTransfer cameras{(state & 1u) != 0};
    const auto accepted = cameras.admit(static_cast<u8>(flags), 2u);
    return (accepted & 2u) | static_cast<uint32_t>(cameras.occupied);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_channel_reference_v1(const char* path, uint32_t bytes) {
    if (!path || !bytes || !readableRange(path, bytes)) return 0;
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
        mode > 2 || !readableRange(data, bytes)) return 0;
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
        !readableRange(rows, count, stride)) return 0;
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
        count > (UINT32_MAX - header) / stride || !readableRange(record, header + count * stride)) return 0;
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
        words > UINT32_MAX / 4 || !readableRange(points, words * 4)) return 0;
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
        words > UINT32_MAX / sizeof(u32) || !readableRange(data, words, sizeof(u32))) return 0;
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
        if (!editor::visitProfiles(i, patch != 0, read, [&](editor::ProfilePath path) {
            path.eachInstance(append);
            append(path.slots.back());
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
        !readableRange(parents, u32(bytes))) return kInvalidU32;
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
        !readableRange(nodes, count, stride)) return UINT32_MAX;
    return editor::projectBrowser({nodes, count}, {reinterpret_cast<editor::BrowserRow*>(nodes + count), count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_parts_v1(clearance::PartRow* rows, u32 count) {
    static_assert(sizeof(clearance::PartRow) == 16);
    return count && rows && count <= UINT32_MAX / sizeof(*rows) &&
        !(reinterpret_cast<uintptr_t>(rows) % alignof(u32)) && readableRange(rows, count, sizeof(*rows)) &&
        clearance::groupParts({rows, count});
}

FRAME_WASM_EXPORT uint32_t frame_wasm_solo_v1(u32 action, const uint8_t* data, u32 count) {
    const auto validInput = [&] {
        return count ? count <= UINT32_MAX / 16u && readableRange(data, count, 16u) : !data;
    };
    const auto guidAt = [&](size_t i) { return Guid128::fromWireBytes(data + i * 16u); };
    switch (action) {
    case 0u: // Status
        return (count == 0u && data == nullptr) ? (documentSolo.active() ? 1u : 0u) : kInvalidU32;
    case 1u: // Enable
    case 3u: { // Toggle
        if (!validInput()) return kInvalidU32;
        std::vector<Guid128> guids;
        guids.reserve(count);
        for (u32 i = 0; i < count; ++i) guids.push_back(guidAt(i));
        return action == 1u ? static_cast<u32>(documentSolo.set(true, guids)) : u32(documentSolo.toggle(guids));
    }
    case 2u: // Disable
        return (count == 0u && data == nullptr) ? static_cast<u32>(documentSolo.set(false, {})) : kInvalidU32;
    case 4u: // C-26. The roots are sorted, so no copy or sort of the live scene is needed.
        if (!validInput()) return kInvalidU32;
        return documentSolo.prune(count, [&](size_t i) { return documentSolo.hasRoot(guidAt(i)); });
    case 5u: // Clear
        return (count == 0u && data == nullptr) ? (documentSolo.clear() ? 1u : 0u) : kInvalidU32;
    default:
        return kInvalidU32;
    }
}

FRAME_WASM_EXPORT uint32_t frame_wasm_solo_visibility_v1(editor::VisibilityRow* rows, const uint8_t* guids,
                                                         u32 count, u32 applySolo) {
    if (!count || !rows || count > UINT32_MAX / sizeof(*rows) ||
        (reinterpret_cast<uintptr_t>(rows) % alignof(u32)) != 0 ||
        !readableRange(rows, count, sizeof(*rows)) || applySolo > 1u) {
        return 0u;
    }
    if (applySolo == 0u) {
        return editor::projectVisibility({rows, count}) ? 1u : 0u;
    }
    if (!documentSolo.active()) {
        return editor::solo::projectSoloVisibilityBytes(documentSolo, nullptr, {rows, count}) ? 1u : 0u;
    }
    if (!guids || count > UINT32_MAX / 16u || !readableRange(guids, count, 16u)) {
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
    if (!data || bytes < 24u || !readableRange(data, bytes)) {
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
    if (!data || bytes < 4u || !readableRange(data, bytes)) {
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
    if (inverse > 1u || !data || bytes < 4u || !readableRange(data, bytes)) {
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

// Plan a TransformBatch from binary request + frozen-pivot records and emit
// an immutable FTB\x01 wire blob (or empty bytes on no-op).
FRAME_WASM_EXPORT uint32_t frame_wasm_transform_plan_v1(const uint8_t* data, u32 bytes) {
    using namespace editor::transform;
    setLastError("");
    if (!data || bytes < 8u || (reinterpret_cast<uintptr_t>(data) % 8u) != 0u || !readableRange(data, bytes)) {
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
        !readableRange(data, bytes)) {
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
FRAME_WASM_EXPORT uint32_t frame_wasm_order_selection_v1(editor::SelectionRow* rows, uint32_t count, u32 toggle) {
    static_assert(sizeof(editor::SelectionRow) == 8);
    if (!rows && !count && !toggle) return editor::orderSelection({}).count;
    if (!rows || !count || count > UINT32_MAX / sizeof(editor::SelectionRow) ||
        reinterpret_cast<uintptr_t>(rows) % alignof(editor::SelectionRow) ||
        !readableRange(rows, count, sizeof(editor::SelectionRow))) return 0;
    const auto plan = editor::orderSelection({rows, count}, toggle != 0);
    if (plan.count) rows[0].order = static_cast<int32_t>(plan.primary);
    return plan.count;
}

// Compact the bitset into the caller's trailing scratch space in ascending ID
// order. If it does not fit, return the required element count for one resize.
FRAME_WASM_EXPORT uint32_t frame_wasm_selection_indices_v1(u32* data, u32 count, u32 capacity) {
    const u32 words = static_cast<u32>((u64(count) + 31u) / 32u);
    if (!data || capacity > count || !readableRange(data, u64(words) + capacity, sizeof(u32), alignof(u32)))
        return UINT32_MAX;
    u32 n = 0;
    editor::comp_sel::visitMaskIndices({data, words}, count, [&](u32 id) {
        if (n < capacity) data[words + n] = id;
        ++n;
    });
    return n;
}

FRAME_WASM_EXPORT const editor::BrowserClick* frame_wasm_browser_click_v1(
    u32 count, u32 row, u32 anchor, u32 shift, u32 ctrl, u32 selected) {
    static_assert(sizeof(editor::BrowserClick) == 20);
    static editor::BrowserClick plan;
    plan = editor::browserClick(count, row, anchor, shift != 0, ctrl != 0, selected != 0);
    return &plan;
}

FRAME_WASM_EXPORT const editor::BrowserNavigation* frame_wasm_browser_navigation_v1(
    u32 key, u32 row, u32 count, u32 children, u32 folded) {
    static_assert(sizeof(editor::BrowserNavigation) == 8);
    static editor::BrowserNavigation plan;
    plan = editor::navigateBrowser(editor::BrowserKey(key), row, count, children != 0, folded != 0);
    return &plan;
}

FRAME_WASM_EXPORT i32 frame_wasm_browser_drop_zone_v1(double offset, double height, u32 children) {
    return editor::browserDropZone(offset, height, children != 0);
}

FRAME_WASM_EXPORT const editor::BrowserScroll* frame_wasm_browser_scroll_v1(
    u32 exit, double prevX, double prevY, double x, double y,
    double width, double height, double elapsed, double position, double maximum) {
    static_assert(sizeof(editor::BrowserScroll) == 16);
    static editor::BrowserScroll step;
    step = editor::browserScroll(exit, prevX, prevY, x, y, width, height, elapsed, position, maximum);
    return &step;
}

// For each mounted row, replace width/pan/tag-count with hit/first/after.
// Coordinates are relative to the actual clipped browser viewport.
FRAME_WASM_EXPORT uint32_t frame_wasm_browser_marquee_v1(
    double x, double y, double px, double py, double width, double height, double top,
    u32 shift, u32 ctrl, double* layout, u32 count) {
    if ((count && !readableRange(layout, u64(count) * 3, sizeof(double), alignof(double))) ||
        !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(px) || !std::isfinite(py) ||
        !(width >= 0) || !(height >= 0) || !std::isfinite(top)) return kInvalidU32;
    const auto box = editor::BrowserMarquee::clip(x, y, px, py, width, height, true);
    for (u32 i = 0; i < count; ++i, top += ui::kObjectRowHeight, layout += 3) {
        const bool hit = box.hits(0, top, width, top + ui::kObjectRowHeight);
        editor::BrowserMarquee::Span span{};
        if (hit && box.tags) {
            if (!(layout[2] >= 0 && layout[2] <= UINT32_MAX)) return kInvalidU32;
            span = box.tagRange(width - ui::kToolSize, layout[0], layout[1], u32(layout[2]));
        }
        layout[0] = hit;
        layout[1] = span.first;
        layout[2] = span.after;
    }
    return u32(box.operation(shift != 0, ctrl != 0)) | (box.tags ? 4u : 0u);
}

static std::span<editor::MoveRow> browserRows(editor::MoveRow* rows, uint32_t count) {
    static_assert(sizeof(editor::MoveRow) == 12);
    if (!rows || !count || reinterpret_cast<uintptr_t>(rows) % alignof(editor::MoveRow) ||
        count > UINT32_MAX / sizeof(editor::MoveRow) ||
        !readableRange(rows, count, sizeof(editor::MoveRow))) return {};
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
    if (!readableRange(ptr, bytes) || bytes < 16u) {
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
    if (!readableRange(ptr, bytes) || bytes < 32u) {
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
    if (!readableRange(ptr, bytes) || bytes < 32u) {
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
    if (!readableRange(ptr, bytes) || bytes < 44u) {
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
    if (!readableRange(ptr, bytes) || bytes < 16u) {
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
    if (!readableRange(ptr, bytes) || bytes < 232u) {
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
        !readableRange(rows, count * stride + sizeof(HierarchyWrite))) return 0;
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
        !readableRange(rows, static_cast<uint32_t>(bytes))) return 0;
    const auto* writes = reinterpret_cast<const HierarchyWrite*>(reinterpret_cast<const uint32_t*>(rows + count) + count);
    auto* poses = reinterpret_cast<HierarchyPose*>(reinterpret_cast<uint8_t*>(rows) + offset);
    return placeHierarchy({rows, count}, {writes, written}, {poses, count + 1});
}

// =============================================================================
// HASH block codec. Native readers and browser workers share validation,
// prediction and the same RFC 1952 stream implementation.
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_hash_block_layout_v1(uint32_t type, uint64_t bytes, const uint8_t* prefix) {
    const size_t n = prefix ? static_cast<size_t>(std::min<uint64_t>(bytes, 12u)) : 0;
    if (type > UINT16_MAX || !readableRange(prefix, n)) return 0;
    return hash::hashBlockLayout(static_cast<hash::RecordType>(type), bytes, {prefix, n});
}

// A raw block returns success (1) and keeps the caller's input. Only
// compressed blocks return a byte handle. Zero denotes failure in both cases.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_decode_block_v2(
    const uint8_t* packedPtr, uint32_t packedLen,
    uint32_t recordType, uint32_t encodingFlags,
    uint32_t maxDecoded, uint32_t valFlags,
    uint32_t maxExclusive, int64_t* outMaxPtr) {
    setLastError("");
    if (!readableRange(packedPtr, packedLen) || (outMaxPtr && !readableRange(outMaxPtr, sizeof(*outMaxPtr)))) {
        setLastError("Invalid HASH decode buffer range"); return 0u;
    }
    if (recordType > UINT16_MAX || encodingFlags > UINT16_MAX) {
        setLastError("Unsupported HASH record type or flags");
        return 0;
    }
    hash::PredictionChecks checks;
    checks.finite = (valFlags & 1u) != 0;
    if (valFlags & 4u) checks.maxExclusive = maxExclusive;
    i64 high = -1;
    if ((valFlags & 2u) && outMaxPtr) checks.maximum = &high;
    std::vector<u8> out;
    std::string error;
    if (!hash::readHashBlock(static_cast<hash::RecordType>(recordType), static_cast<u16>(encodingFlags),
                               {packedPtr, packedLen}, maxDecoded, out, checks, &error)) {
        if (error == "Non-finite Float32 in HASH geometry") error = "Invalid HASH geometry";
        setLastError(error.empty() ? "Invalid HASH block" : std::move(error));
        return 0;
    }
    if (checks.maximum) std::memcpy(outMaxPtr, &high, sizeof(high));
    return encodingFlags & ~255u ? storeBytesResult(std::move(out)) : 1u;
}

// Fused HASH block encode: picks smallest among uncompressed, gzip(raw), and gzip(preparePredict(raw)).
// Writes winning encoding flags (0, ZIP=256, or ZIP|PREDICT=768) into *outFlagsPtr.
FRAME_WASM_EXPORT uint32_t frame_wasm_hash_encode_block_v2(
    const uint8_t* rawPtr, uint32_t rawLen, uint32_t recordType, uint32_t* outFlagsPtr) {
    setLastError("");
    if (!readableRange(rawPtr, rawLen) || !outFlagsPtr || !readableRange(outFlagsPtr, sizeof(*outFlagsPtr))) {
        setLastError("Invalid HASH encode buffer range"); return 0u;
    }
    std::span<const u8> raw(rawPtr, rawLen);
    if (recordType > 65535u || !hash::typeWidth(static_cast<hash::RecordType>(recordType))) {
        setLastError("Unsupported HASH record type"); return 0u;
    }
    std::vector<u8> bestBytes;
    const u16 flags = hash::encodeHashBlock(static_cast<hash::RecordType>(recordType), raw, bestBytes);
    const uint32_t resultFlags = flags;
    std::memcpy(outFlagsPtr, &resultFlags, sizeof(resultFlags));
    return flags ? storeBytesResult(std::move(bestBytes)) : 1u;
}

// ============================================================================
// Stage U4m: Unified Component Selection & Viewport/Gizmo Selection FSM ABI
// ============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_comp_validate_v1(const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (!data || bytes < 40u || !readableRange(data, bytes)) {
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
    if (!data || bytes < 32u || (bytes % 4u) != 0u || !readableRange(data, bytes)) {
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
    auto fail = [](const char* message) { setLastError(message); return 0u; };
    const size_t alignment = action == 3 ? alignof(Vec3d) : action < 3 ? alignof(u32) : 1;
    if (!readableRange(data, bytes, 1, alignment) || (action < 4 && bytes % sizeof(u32)))
        return fail("Invalid component set op buffer");
    auto store = [&](std::initializer_list<u32> header,
                     std::span<const u32> first = {}, std::span<const u32> second = {}) {
        const u64 size = (u64(header.size()) + first.size() + second.size()) * sizeof(u32);
        std::vector<u8> out;
        if (size > out.max_size() || ((!first.empty() || !second.empty()) && size > ExpansionBudget::remainingBytes()))
            return fail("Component selection result does not fit in memory");
        out.reserve(static_cast<size_t>(size));
        auto append = [&](std::span<const u32> values) {
            if (values.empty()) return;
            const auto* p = reinterpret_cast<const u8*>(values.data());
            out.insert(out.end(), p, p + values.size_bytes());
        };
        append({header.begin(), header.size()});
        append(first);
        append(second);
        return storeBytesResult(std::move(out));
    };

    if (action == 4u) {
        const std::string_view tok = bytes ? std::string_view(reinterpret_cast<const char*>(data), bytes) : std::string_view{};
        EdgePair pair{};
        const bool ok = parseMeshEdgeKey(tok, op, pair);
        return store({u32(ok), ok ? pair.a : kInvalidU32, ok ? pair.b : kInvalidU32});
    }
    const std::span<const u32> words(reinterpret_cast<const u32*>(data), bytes / sizeof(u32));
    if (action == 0u) {
        if (op > 2 || words.size() < 2 || u64(words[0]) + words[1] != words.size() - 2)
            return fail("Invalid merge packet");
        const auto current = words.subspan(2, words[0]);
        std::vector<u32> state(current.begin(), current.end());
        mergeOrderedIndices(state, words.last(words[1]), static_cast<SetOp>(op));
        return store({u32(state.size())}, state);
    }
    if (action == 1u) {
        if (op > 3 || words.size() < 2 || words[1] != words.size() - 2)
            return fail("Invalid invert packet");
        std::vector<u32> inv;
        const bool applied = invertMeshSelection(static_cast<Mode>(op), words[0], words.subspan(2), inv);
        if (!applied && op != u32(Mode::Object)) return fail("Inverted selection does not fit in memory");
        return store({u32(applied), u32(inv.size())}, inv);
    }
    if (action == 2u) {
        if (op > 3 || words.size() < 5) return fail("Invalid spline connected packet");
        const u32 segments = words[1], cells = words[2];
        const u64 offsets = cells ? u64(cells) + 1 : 0;
        if (u64(segments) * 2 + offsets + words[3] + words[4] != words.size() - 5)
            return fail("Invalid spline connected packet");
        auto body = words.subspan(5);
        auto take = [&](size_t n) {
            const auto slice = body.first(n);
            body = body.subspan(n);
            return slice;
        };
        SplineCageTopologyView topo{};
        topo.vertexCount = words[0];
        topo.segmentCount = segments;
        topo.segA = take(segments);
        topo.segB = take(segments);
        topo.cellCount = cells;
        topo.cellEdgeOffsets = take(static_cast<size_t>(offsets));
        topo.cellEdges = take(words[3]);
        std::vector<u32> items;
        const bool found = traverseSplineConnected(static_cast<Mode>(op), topo, body, items);
        return store({u32(found), u32(items.size())}, items);
    }
    if (action == 3u) {
        if (words.size() < 2) return fail("Invalid spline loop packet");
        const u32 vertices = words[0], segments = words[1];
        const u64 vectors = u64(vertices) + u64(segments) * 2;
        if (vectors * sizeof(Vec3d) + u64(segments) * 2 * sizeof(u32) != bytes - 8u)
            return fail("Invalid spline loop packet");
        const std::span<const Vec3d> points(reinterpret_cast<const Vec3d*>(data + 8), static_cast<size_t>(vectors));
        const auto ends = words.last(size_t(segments) * 2);
        std::vector<u32> outSegs, outVerts;
        const bool found = walkSplineLoop(vertices, ends.first(segments), ends.last(segments),
                                          points.first(vertices), points.subspan(vertices, segments),
                                          points.last(segments), op, outSegs, outVerts);
        return store({u32(found), u32(outSegs.size()), u32(outVerts.size())}, outSegs, outVerts);
    }
    setLastError("Unknown component set op action");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_viewport_sel_policy_v1(u32 queryKind, const uint8_t* data, u32 bytes) {
    setLastError("");
    using namespace editor::comp_sel;
    if (!data || !readableRange(data, bytes)) {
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
        if (bytes != 1u || (*data & ~7u)) {
            setLastError("Invalid gizmo press flags");
            return kInvalidU32;
        }
        return static_cast<u32>(editor::gesture::routeGizmoPress(
            (*data & 1u) != 0, (*data & 2u) != 0, (*data & 4u) != 0));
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

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_material_validate_v1(uint32_t op, uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (op == 5u) {
        // Borrow aligned Float64 rows. The leading u32 carries the exact source
        // count on input and the normalized length on output. No result handle.
        struct Row { u32 count, reserved; f64 values[MaterialRecord::parameterCount + 1]; };
        static_assert(sizeof(Row) == (MaterialRecord::parameterCount + 2) * sizeof(f64));
        if (!bytes || bytes % sizeof(Row) || !readableRange(data, bytes, 1, alignof(Row))) return 0u;
        for (auto& row : std::span(reinterpret_cast<Row*>(data), bytes / sizeof(Row))) {
            const size_t size = MaterialRecord::normalizeHashParameters(row.values, row.count);
            if (!size) return 0u;
            row.count = static_cast<u32>(size);
        }
        return 1u;
    }
    if (!readableRange(data, bytes)) { setLastError("Invalid material validate buffer"); return 0u; }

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
        constexpr size_t valueBytes = sizeof(u8) + sizeof(f64);
        size_t off = 0u;
        uint32_t flags = 0u, existingCount = 0u, nameLen = 0u, paramCount = 0u;
        if (!readU32Packet(data, bytes, off, flags) ||
            !readU32Packet(data, bytes, off, existingCount) ||
            !readU32Packet(data, bytes, off, nameLen) ||
            !readU32Packet(data, bytes, off, paramCount) ||
            nameLen > bytes - off || paramCount > (bytes - off - nameLen) / (sizeof(u32) + valueBytes)) {
            setLastError("Malformed material.create packet");
            return 0u;
        }
        std::optional<std::string_view> rawName;
        if (flags & 1u) rawName = std::string_view(reinterpret_cast<const char*>(data + off), nameLen);
        off += nameLen;
        MaterialRecord rec{};
        std::string err;
        Status st = validateCreate(nullptr, rawName, (flags & 2u) != 0u, existingCount, rec, err);
        for (uint32_t i = 0u; i < paramCount; ++i) {
            std::string_view key;
            if (!readStrViewPacket(data, bytes, off, key) || bytes - off < valueBytes) {
                setLastError("Malformed material.create param");
                return 0u;
            }
            const auto kind = data[off++];
            // Check packet framing to the end, but never mutate beyond the first error.
            if ((flags & 4u) && st == Status::Ok) {
                f64 value = std::numeric_limits<f64>::quiet_NaN();
                if (!kind) std::memcpy(&value, data + off, sizeof(value));
                st = setCreateParameter(key, value, rec, err);
            }
            off += sizeof(f64);
        }
        const auto arr = rec.toParamsArray();
        out.reserve(4 * sizeof(u32) + arr.size() * sizeof(f64) + err.size() + rec.name.size());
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
    if (!readableRange(data, bytes)) { setLastError("Invalid material tags buffer"); return 0u; }
    size_t off = 0u;
    std::vector<uint8_t> out;

    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    auto readList = [&](auto& dst) {
        uint32_t n = 0u;
        if (!readU32Packet(data, bytes, off, n) || n > (bytes - off) / 4u || n > dst.max_size()) return false;
        if (n > dst.capacity()) {
            if (!memory.take((n - dst.capacity()) * uint64_t(sizeof(dst[0])))) return false;
            dst.reserve(n);
        }
        dst.resize(n);
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(dst[0])>, uint32_t>) {
            if (n) std::memcpy(dst.data(), data + off, size_t(n) * 4u);
            off += size_t(n) * 4u;
        } else {
            for (auto& value : dst) if (!readStrViewPacket(data, bytes, off, value)) return false;
        }
        return true;
    };
    auto readIndex = [&](PatchCellIndex& index) {
        uint32_t n = 0u;
        std::vector<std::string> keys;
        if (!readU32Packet(data, bytes, off, n) || n > (bytes - off) / 4u || n > keys.max_size() ||
            !memory.take(uint64_t(n) * (sizeof(std::string) + 2u * sizeof(void*)))) return false;
        keys.reserve(n);
        for (uint32_t i = 0u; i < n; ++i) {
            std::string_view key;
            if (!readStrViewPacket(data, bytes, off, key)) return false;
            if (!key.empty() && !memory.take(sizeof(decltype(index.byKey)::value_type) + uint64_t(key.size()) * 2u))
                return false;
            keys.emplace_back(key);
        }
        index = PatchCellIndex(std::move(keys));
        return true;
    };
    struct Surfaces {
        std::vector<std::vector<u32>> cells;
        std::vector<std::vector<std::string_view>> keys;
        std::vector<NamedSurfaceSpec> specs;
    };
    auto readSurfaces = [&](Surfaces& dst) {
        uint32_t n = 0u;
        if (!readU32Packet(data, bytes, off, n) || n > (bytes - off) / 12u ||
            !memory.take(uint64_t(n) * (sizeof(dst.cells[0]) + sizeof(dst.keys[0]) + sizeof(dst.specs[0])))) return false;
        dst.cells.resize(n);
        dst.keys.resize(n);
        dst.specs.resize(n);
        for (uint32_t i = 0u; i < n; ++i) {
            std::string_view name;
            if (!readStrViewPacket(data, bytes, off, name) || !readList(dst.cells[i]) || !readList(dst.keys[i]))
                return false;
            dst.specs[i] = {name, dst.cells[i], dst.keys[i]};
        }
        return true;
    };

    if (op == 0u) {
        // resolveTagCells
        PatchCellIndex index;
        Surfaces surfs;
        if (!readIndex(index) || !readSurfaces(surfs)) { setLastError("Malformed cell keys or surfaces"); return 0u; }
        std::string_view tagSurf;
        std::vector<std::string_view> tagSurfs, tagKeys;
        std::vector<uint32_t> tagCells;
        if (!readStrViewPacket(data, bytes, off, tagSurf) || !readList(tagSurfs) ||
            !readList(tagCells) || !readList(tagKeys)) {
            setLastError("Malformed tag cell spec");
            return 0u;
        }
        ResolvedTagCells res;
        resolveTagCells(index, surfs.specs, tagSurf, tagSurfs, tagCells, tagKeys, res);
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
        PatchCellIndex index;
        if (!readIndex(index)) { setLastError("Malformed cell keys"); return 0u; }
        uint32_t itemCount = 0u;
        if (!readU32Packet(data, bytes, off, itemCount) || (bytes - off) / 5u < itemCount ||
            !memory.take(uint64_t(itemCount) * sizeof(CellArgItem))) { setLastError("Malformed cell arg items"); return 0u; }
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
        if (!readU32Packet(data, bytes, off, objCount) || (bytes - off) / 28u < objCount) { setLastError("Malformed diag objects"); return 0u; }
        struct ObjHold {
            std::string_view hash, name;
            bool hasMesh = false;
            u32 triCount = 0u;
            PatchCellIndex index;
            Surfaces surfs;
            std::vector<std::vector<std::string_view>> tagSurfs, tagKeys;
            std::vector<std::vector<u32>> tagCells;
            std::vector<DiagnosticTagInput> tags;
        };
        if (!memory.take(uint64_t(objCount) * (sizeof(ObjHold) + sizeof(DiagnosticObjectInput)))) {
            setLastError("Insufficient memory for material diagnostics");
            return 0u;
        }
        std::vector<ObjHold> holds(objCount);
        for (uint32_t oi = 0u; oi < objCount; ++oi) {
            auto& h = holds[oi];
            uint32_t hasMesh = 0u, triCount = 0u;
            if (!readStrViewPacket(data, bytes, off, h.hash) ||
                !readStrViewPacket(data, bytes, off, h.name) ||
                !readU32Packet(data, bytes, off, hasMesh) ||
                !readU32Packet(data, bytes, off, triCount) ||
                !readIndex(h.index) || !readSurfaces(h.surfs)) {
                setLastError("Malformed diag object header or surfaces");
                return 0u;
            }
            h.hasMesh = (hasMesh != 0u);
            h.triCount = triCount;
            uint32_t tagCount = 0u;
            if (!readU32Packet(data, bytes, off, tagCount) || (bytes - off) / 32u < tagCount ||
                !memory.take(uint64_t(tagCount) * (sizeof(h.tagSurfs[0]) + sizeof(h.tagKeys[0]) +
                                                   sizeof(h.tagCells[0]) + sizeof(h.tags[0])))) { setLastError("Malformed diag tags"); return 0u; }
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
                    !readList(h.tagSurfs[ti]) ||
                    !readList(h.tagCells[ti]) ||
                    !readList(h.tagKeys[ti])) {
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
            inputs.push_back({h.hash, h.name, h.hasMesh, h.triCount, &h.index, h.surfs.specs, h.tags});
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
        if (!readU32Packet(data, bytes, off, cellCount) || cellCount > (bytes - off) / 4u ||
            !memory.take(uint64_t(cellCount) * 4u)) { setLastError("Malformed canonical key batch"); return 0u; }
        appendU32Le(out, cellCount);
        std::vector<std::string_view> edges;
        for (uint32_t ci = 0u; ci < cellCount; ++ci) {
            if (!readList(edges)) { setLastError("Malformed edge list"); return 0u; }
            appendStrPacket(out, canonicalPatchCellKey(edges));
        }
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown material tags op");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_material_shortcut_v1(u32 key, u32 ctrl, u32 active, u32 hovered) {
    return static_cast<u32>(editor::material::shelfShortcut(key, ctrl != 0, active != 0, hovered != 0));
}

// One borrowed packet [first slot, null-separated ASCII names]. A u64 suffix
// requires at most 20 digits, plus "mat" and the separator.
FRAME_WASM_EXPORT uint32_t frame_wasm_material_insert_v1(u32* data, u32 count, u32 requested,
                                                       double serial, u32 amount) {
    if (!amount || amount > kInvalidU32 - count || !std::isfinite(serial) || serial < 0 ||
        serial >= 0x1p64 || serial != std::trunc(serial) ||
        !readableRange(data, 4 + 24 * u64(amount), 1, alignof(u32))) return kInvalidU32;
    const auto plan = editor::material::shelfInsert(count, requested, static_cast<u64>(serial));
    *data = plan.first;
    auto* begin = reinterpret_cast<char*>(data + 1);
    auto* next = begin;
    for (u32 i = 0; i < amount; ++i) {
        const auto name = plan.name(i);
        if (i) *next++ = 0;
        std::memcpy(next, name.data(), name.size());
        next += name.size();
    }
    return static_cast<u32>(next - begin);
}

// Caller owns [active, anchor, ordered material slots...] with room for all cards.
FRAME_WASM_EXPORT uint32_t frame_wasm_material_select_v1(
    u32* data, u32 count, u32 hidden, u32 length, u32 clicked, u32 shift, u32 ctrl,
    u32 columns, double left, double top, double cardWidth, double cardHeight,
    double x, double y, double px, double py, double width, double height, u32 scope) {
    if (scope > static_cast<u32>(editor::material::ShelfScope::All) ||
        length > count || !readableRange(data, u64(count) + 2u, sizeof(u32), alignof(u32)) ||
        (clicked != kInvalidU32 && (clicked >= count || clicked == hidden))) return kInvalidU32;
    if (columns) {
        if (!(cardWidth > 0 && cardHeight > 0 && width >= 0 && height >= 0))
            return kInvalidU32;
        for (double value : {left,top,cardWidth,cardHeight,x,y,px,py,width,height})
            if (!std::isfinite(value)) return kInvalidU32;
    }
    const editor::material::ShelfPick input{count, hidden, clicked, shift != 0, ctrl != 0, columns,
                                          left, top, cardWidth, cardHeight, x, y, px, py, width, height,
                                          static_cast<editor::material::ShelfScope>(scope)};
    std::vector<u32> members(data + 2, data + 2 + length);
    const auto result = editor::material::selectShelf(input, members, {data[0], data[1]});
    if (members.size() > count) return kInvalidU32;
    data[0] = result.active;
    data[1] = result.anchor;
    std::copy(members.begin(), members.end(), data + 2);
    return static_cast<u32>(members.size());
}

FRAME_WASM_EXPORT uint32_t frame_wasm_material_shelf_plan_v1(uint32_t op, const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (!readableRange(data, bytes)) { setLastError("Invalid material shelf buffer"); return 0u; }
    size_t off = 0u;
    std::vector<uint8_t> out;

    if (op == 0u || op == 2u) {
        uint32_t count = 0u, defaultIdx = 0u;
        const bool aliasesOnly = op == 0u;
        // During planning only remap, flags, the ordered indices and hash slots
        // need storage. The input stays borrowed until the result is written.
        if (!readU32Packet(data, bytes, off, count) || !readU32Packet(data, bytes, off, defaultIdx) ||
            bytes - off != uint64_t(count) * sizeof(ShelfAliasRow) ||
            reinterpret_cast<uintptr_t>(data + off) % alignof(ShelfAliasRow) ||
            uint64_t(count) * (aliasesOnly ? 12u : 17u) + 4u > ExpansionBudget::remainingBytes()) {
            setLastError("Malformed material shelf table");
            return 0u;
        }
        const auto* rows = reinterpret_cast<const ShelfAliasRow*>(data + off);
        CleanupPlan plan;
        planMaterialCleanup({rows, count}, defaultIdx, plan, aliasesOnly);
        out.reserve(4u + static_cast<size_t>(count) * (aliasesOnly ? 4u : 5u));
        appendU32Le(out, count);
        for (u32 r : plan.remap) appendU32Le(out, r);
        out.insert(out.end(), plan.toDelete.begin(), plan.toDelete.end());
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
    if (op == 3u) {
        // resolveEffectiveMaterialChains: u32 count, count * {u32 parentIdx, u32 replicaSourceIdx, u32 flags}
        uint32_t count = 0u;
        if (!readU32Packet(data, bytes, off, count) || (bytes - off) / 12u < count ||
            uint64_t(count) * (sizeof(EffectiveOwnerRow) + sizeof(EffectiveResolution) + 8u) > ExpansionBudget::remainingBytes()) {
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
    if (op == 4u) {
        const auto file = std::string_view(reinterpret_cast<const char*>(data), bytes);
        appendU32Le(out, isPackedMaterialMap(file) ? 1u : 0u);
        return storeBytesResult(std::move(out));
    }
    setLastError("Unknown material shelf op");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_appearance_report_v1(const uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::material;
    setLastError("");
    if (bytes < 24u || !readableRange(data, bytes) || !data) { setLastError("Malformed appearance report header"); return 0u; }
    size_t off = 0u;
    uint32_t cornerCount = 0u, triCount = 0u, hasUv = 0u, reqCornerCount = 0u, reqFaceCount = 0u, tagCount = 0u;
    if (!readU32Packet(data, bytes, off, cornerCount) ||
        !readU32Packet(data, bytes, off, triCount) ||
        !readU32Packet(data, bytes, off, hasUv) ||
        !readU32Packet(data, bytes, off, reqCornerCount) ||
        !readU32Packet(data, bytes, off, reqFaceCount) ||
        !readU32Packet(data, bytes, off, tagCount)) {
        setLastError("Invalid appearance report dimensions");
        return 0u;
    }
    const uint64_t sampleBytes = (hasUv ? uint64_t(cornerCount) * 8u : 0u) +
                                 (uint64_t(reqCornerCount) + reqFaceCount) * 4u;
    ExpansionBudget memory{ExpansionBudget::remainingBytes()};
    if (sampleBytes + uint64_t(tagCount) * 16u > bytes - off ||
        !memory.take(sampleBytes) ||
        !memory.take(uint64_t(tagCount) * (sizeof(std::vector<u32>) + sizeof(AppearanceTagInput) + sizeof(AppearanceTagReport))) ||
        !memory.take(uint64_t(tagCount) * (uint64_t(reqFaceCount) * 2u + 4u)) ||
        (hasUv && !memory.take(uint64_t(reqCornerCount) * 16u))) {
        setLastError("Invalid appearance report size");
        return 0u;
    }
    std::vector<float> uvCopy;
    if (hasUv != 0u) {
        const size_t uvFloats = static_cast<size_t>(cornerCount) * 2u;
        uvCopy.resize(uvFloats);
        if (uvFloats > 0u) { std::memcpy(uvCopy.data(), data + off, uvFloats * 4u); off += uvFloats * 4u; }
    }
    std::vector<uint32_t> reqCorners(reqCornerCount), reqFaces(reqFaceCount);
    if (reqCornerCount > 0u) { std::memcpy(reqCorners.data(), data + off, static_cast<size_t>(reqCornerCount) * 4u); off += static_cast<size_t>(reqCornerCount) * 4u; }
    if (reqFaceCount > 0u) { std::memcpy(reqFaces.data(), data + off, static_cast<size_t>(reqFaceCount) * 4u); off += static_cast<size_t>(reqFaceCount) * 4u; }

    std::vector<std::vector<uint32_t>> tagWords(tagCount);
    std::vector<AppearanceTagInput> tagInputs(tagCount);
    for (uint32_t ti = 0u; ti < tagCount; ++ti) {
        std::string_view tUid, mUid;
        uint32_t hasMask = 0u, wordCount = 0u;
        if (!readStrViewPacket(data, bytes, off, tUid) ||
            !readStrViewPacket(data, bytes, off, mUid) ||
            !readU32Packet(data, bytes, off, hasMask) ||
            !readU32Packet(data, bytes, off, wordCount) ||
            (bytes - off) / 4u < wordCount || !memory.take(uint64_t(wordCount) * 4u + tUid.size() + mUid.size())) {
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

// Mesh and patch projections consume the same validated options. The packet
// owns an output span followed by positions and indices or patch side counts.
FRAME_WASM_EXPORT uint32_t frame_wasm_uv_unwrap(uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::uv;
    setLastError("");
    size_t offset = 0;
    uint32_t flags, points, elements, selected;
    double padding, scale;
    std::string_view method, axis;
    if (!readableRange(data, bytes, 1, alignof(f64)) ||
        !readU32Packet(data, bytes, offset, flags) || !readU32Packet(data, bytes, offset, points) ||
        !readU32Packet(data, bytes, offset, elements) || !readU32Packet(data, bytes, offset, selected) ||
        !readF64Packet(data, bytes, offset, padding) || !readF64Packet(data, bytes, offset, scale) ||
        !readStrViewPacket(data, bytes, offset, method) || !readStrViewPacket(data, bytes, offset, axis)) {
        setLastError("Malformed UV unwrap packet");
        return 0;
    }
    const bool patch = flags & 1u, partial = flags & 2u;
    const u64 start = (u64(offset) + 7) & ~u64(7);
    const u64 output = start + u64(selected) * sizeof(f64);
    const u64 positions = output + (patch ? u64(points) * sizeof(Vec2d) : u64(elements) * sizeof(Vec2f));
    const u64 indices = positions + u64(points) * (patch ? sizeof(Vec3d) : sizeof(Vec3f));
    if ((flags & ~3u) || (patch ? partial : elements % 3u != 0) || (!partial && selected) ||
        indices + u64(elements) * sizeof(u32) != bytes) {
        setLastError("Invalid UV unwrap layout");
        return 0;
    }
    uv_tools::UvFaces faces{};
    std::string error;
    if (parseUnwrapRequest(method, axis, padding, scale, faces, error) != Status::Ok) {
        setLastError(std::move(error));
        return 0;
    }
    const std::span<const u32> ids{reinterpret_cast<const u32*>(data + size_t(indices)), elements};
    if (patch) {
        faces.counts = ids;
        faces.corners = {reinterpret_cast<const Vec3d*>(data + size_t(positions)), points};
        if (uv_tools::projectUvFaces(faces, {}, {reinterpret_cast<Vec2d*>(data + size_t(output)), points})) return 1;
        setLastError("Invalid UV projection or patch cell layout");
        return 0;
    }
    std::vector<u32> subset;
    if (partial) {
        const std::span<const f64> raw{reinterpret_cast<const f64*>(data + size_t(start)), selected};
        if (validateUvSubset(raw, elements / 3, nullptr, subset, error) != Status::Ok) {
            setLastError(std::move(error));
            return 0;
        }
        faces.subset = subset;
    }
    faces.positions = {reinterpret_cast<const Vec3f*>(data + size_t(positions)), points};
    faces.indices = ids;
    if (uv_tools::projectUvFaces(faces, {reinterpret_cast<Vec2f*>(data + size_t(output)), elements}, {})) return 1;
    setLastError("Invalid UV projection or face index");
    return 0;
}

// One aligned packet contains the request, optional face IDs, then the working
// coordinates. Rejecting an edit never publishes a partially modified buffer.
FRAME_WASM_EXPORT uint32_t frame_wasm_uv_transform(uint8_t* data, uint32_t bytes) {
    using namespace frame;
    using namespace frame::editor::uv;
    setLastError("");
    size_t offset = 0;
    uint32_t flags, nt, ns, np, points, faces;
    double rotation, padding;
    if (!readableRange(data, bytes, 1, alignof(f64)) ||
        !readU32Packet(data, bytes, offset, flags) || !readU32Packet(data, bytes, offset, nt) ||
        !readU32Packet(data, bytes, offset, ns) || !readU32Packet(data, bytes, offset, np) ||
        !readU32Packet(data, bytes, offset, points) || !readU32Packet(data, bytes, offset, faces) ||
        !readF64Packet(data, bytes, offset, rotation) || !readF64Packet(data, bytes, offset, padding)) {
        setLastError("Malformed UV transform packet");
        return 0;
    }
    const bool mesh = flags & 64u, partial = flags & 128u;
    const u64 vectorBytes = (u64(nt) + ns + np + faces) * sizeof(f64);
    const u64 pointBytes = u64(points) * (mesh ? sizeof(Vec2f) : sizeof(Vec2d));
    if ((flags & ~255u) || (nt && !(flags & 8u)) || (ns && !(flags & 16u)) || (np && !(flags & 32u)) ||
        (mesh ? points % 3 != 0 : partial) || (!partial && faces) || vectorBytes + pointBytes != bytes - offset) {
        setLastError("Invalid UV transform layout");
        return 0;
    }
    const auto read = [&](uint32_t count) {
        const auto* p = reinterpret_cast<const f64*>(data + offset);
        offset += size_t(count) * sizeof(f64);
        return std::span<const f64>{p, count};
    };
    const VectorInput t = (flags & 8u) ? VectorInput(read(nt)) : std::nullopt;
    const VectorInput s = (flags & 16u) ? VectorInput(read(ns)) : std::nullopt;
    const VectorInput p = (flags & 32u) ? VectorInput(read(np)) : std::nullopt;
    TransformPlan plan;
    std::string error;
    if (validateTransformRequest(t, s, flags & 1u, flags & 2u, rotation, p, flags & 4u,
                                 padding, plan, error) != Status::Ok) {
        setLastError(std::move(error));
        return 0;
    }
    if (!mesh) {
        if (plan.apply({reinterpret_cast<Vec2d*>(data + offset), points})) return 2;
        setLastError("UV transform produced non-finite coordinates");
        return 0;
    }
    std::vector<u32> order;
    std::optional<std::span<const u32>> subset;
    if (partial) {
        std::vector<u8> membership;
        if (validateUvSubset(read(faces), points / 3, &membership, order, error) != Status::Ok) {
            setLastError(std::move(error));
            return 0;
        }
        subset = order;
    }
    const std::span<Vec2f> uv{reinterpret_cast<Vec2f*>(data + offset), points};
    bool changed = false;
    if (!plan.applyFaces(uv, {}, subset, uv, changed, error)) {
        setLastError(std::move(error));
        return 0;
    }
    return changed ? 2u : 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_template_options(uint8_t* data, uint32_t bytes) {
    using namespace frame::editor::uv;
    setLastError("");
    size_t off = 0;
    double width, height, lineWidth;
    uint32_t hasLineWidth;
    std::string_view bg, ink;
    if (!readableRange(data, bytes, 1, alignof(uint32_t)) ||
        !readF64Packet(data, bytes, off, width) || !readF64Packet(data, bytes, off, height) ||
        !readF64Packet(data, bytes, off, lineWidth) || !readU32Packet(data, bytes, off, hasLineWidth) ||
        !readStrViewPacket(data, bytes, off, bg) || !readStrViewPacket(data, bytes, off, ink)) {
        setLastError("Malformed uv.renderTemplate options packet");
        return 0;
    }
    uint32_t out[4]{};
    std::string error;
    if (validateTemplateOptions(width, height, hasLineWidth != 0, lineWidth, bg, ink,
                                out[0], out[1], out[2], out[3], error) != Status::Ok) {
        setLastError(std::move(error));
        return 0;
    }
    std::memcpy(data, out, sizeof(out));
    return 1;
}

// Each selected row has a 16-byte header (sides, next size, previous size,
// change flag). Float64 loops follow all headers. No unselected cell crosses
// the boundary. Only a successful packet may be published by the host.
FRAME_WASM_EXPORT uint32_t frame_wasm_uv_patch(uint8_t* data, uint32_t bytes, uint32_t rows, uint32_t supplied) {
    using namespace frame;
    using namespace frame::editor::uv;
    setLastError("");
    const u64 header = u64(rows) * 4 * sizeof(u32);
    if (!rows || supplied > 1 || header > bytes || !readableRange(data, bytes, 1, alignof(Vec2d))) {
        setLastError("Malformed patch UV header");
        return 0;
    }
    auto* keys = reinterpret_cast<u32*>(data);
    size_t off = static_cast<size_t>(header);
    bool any = false;
    std::string error;
    for (u32 i = 0; i < rows; ++i, keys += 4) {
        const size_t n = keys[1], m = keys[2];
        const u64 size = (u64(n) + m) * sizeof(Vec2d);
        if (size > bytes - off) {
            setLastError("Truncated patch UV payload");
            return 0;
        }
        const auto* p = reinterpret_cast<const Vec2d*>(data + off);
        const auto sides = supplied ? std::optional<size_t>(keys[0]) : std::nullopt;
        bool changed;
        if (patchLoopChange({p + n, m}, {p, n}, sides, changed, error) != Status::Ok) {
            setLastError(std::move(error));
            return 0;
        }
        keys[3] = changed;
        any |= changed;
        off += static_cast<size_t>(size);
    }
    if (off != bytes) {
        setLastError("Unexpected patch UV payload");
        return 0;
    }
    return any ? 2 : 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_normal_map_settings_v1(
    const uint8_t* pathPtr, uint32_t pathLen,
    const uint8_t* rgbaPtr, uint32_t width, uint32_t height,
    uint32_t* outWords16) {
    using namespace frame;
    if (!outWords16 || (reinterpret_cast<uintptr_t>(outWords16) % alignof(uint32_t)) != 0u ||
        !readableRange(outWords16, 64u)) return -1;
    if (!readableRange(pathPtr, pathLen)) return -1;
    const uint64_t pixels = static_cast<uint64_t>(width) * height;
    if (!readableRange(rgbaPtr, pixels, 4u)) return -1;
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

// Borrow only fixed-layout rows whose packet size and alignment the caller
// has already checked. All replicas and transforms are evaluated synchronously.
template<class T>
std::span<const T> replicaRows(const u8* data, size_t& off, u32 count) {
    const auto* rows = reinterpret_cast<const T*>(data + off);
    off += size_t(count) * sizeof(T);
    return {rows, count};
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_relative_frame_v1(
    const uint8_t* ptr, uint32_t bytes, double* outMatrices16, uint32_t maxQueries) {
    using namespace frame::editor::replica;
    setLastError("");
    if (bytes < 16u || !readableRange(ptr, bytes, 1, alignof(SceneNode))) {
        setLastError("Invalid relative frame packet");
        return kNone;
    }
    size_t off = 0u;
    uint32_t magic = 0u, nodeCount = 0u, queryCount = 0u, flags = 0u;
    if (!readU32Packet(ptr, bytes, off, magic) || magic != 0x31465252u ||
        !readU32Packet(ptr, bytes, off, nodeCount) || !readU32Packet(ptr, bytes, off, queryCount) ||
        !readU32Packet(ptr, bytes, off, flags) ||
        queryCount > maxQueries) {
        setLastError("Malformed relative frame header");
        return kNone;
    }
    std::span<u8> requestedWorlds;
    if (queryCount > 0u) {
        const u64 resultBytes = u64(queryCount) * sizeof(Mat4d);
        const u64 outputBytes = resultBytes + ((flags & 2u) ? nodeCount : 0u);
        if (!readableRange(outMatrices16, outputBytes, 1, alignof(double)) ||
            rangesOverlapU4n(ptr, bytes, outMatrices16, static_cast<size_t>(outputBytes))) {
            setLastError("Invalid relative frame output buffer");
            return kNone;
        }
        if (flags & 2u) {
            requestedWorlds = {reinterpret_cast<u8*>(outMatrices16) + resultBytes, nodeCount};
            std::fill(requestedWorlds.begin(), requestedWorlds.end(), 0);
        }
    }
    bool complete = true;
    const bool hasHops = (flags & 1u) != 0u;
    static_assert(sizeof(SceneNode) == 304u && offsetof(SceneNode, localMm) == 16u);
    if (u64(nodeCount) * sizeof(SceneNode) + u64(queryCount) * (hasHops ? 12 : 8) > bytes - off) {
        setLastError("Invalid relative frame table size");
        return kNone;
    }
    const auto nodes = replicaRows<SceneNode>(ptr, off, nodeCount);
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
            if (!readU32Packet(ptr, bytes, off, hopCount) ||
                (bytes - off) / 4u < hopCount) {
                setLastError("Truncated spline occurrence hop chain");
                return kNone;
            }
            const auto hops = replicaRows<u32>(ptr, off, hopCount);
            ok = splineOccurrenceFrame(nodes, srcSlot, tgtSlot, hops, rel, requestedWorlds);
        } else {
            ok = objectRelativeFrame(nodes, srcSlot, tgtSlot, rel, requestedWorlds);
        }
        if (ok) std::memcpy(outMatrices16 + static_cast<size_t>(q) * 16u, rel.m, sizeof(rel.m));
        else complete = false;
    }
    if (!complete) {
        if (std::find(requestedWorlds.begin(), requestedWorlds.end(), 1) != requestedWorlds.end()) return 0u;
        setLastError("Invalid affine parent chain");
        return kNone;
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
        !readableRange(worldMat16, 16u, sizeof(double)) ||
        !readableRange(outColsAndInv15, 15u, sizeof(double)) ||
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

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_dirty_v1(
    frame::editor::replica::DirtyNode* rows, uint32_t count, uint32_t changedCount, uint32_t mode) {
    using namespace frame::editor::replica;
    static_assert(sizeof(DirtyNode) == 12 && offsetof(DirtyNode, kind) == 8 && offsetof(DirtyNode, disabled) == 9);
    if (mode > 2u || !count || !readableRange(rows, uint64_t(count) * (sizeof(DirtyNode) + (mode == 2 ? 5u : 1u)) +
                                         uint64_t(changedCount) * sizeof(u32), 1, alignof(DirtyNode))) return 0;
    auto* changed = reinterpret_cast<u32*>(rows + count);
    auto* result = changed + changedCount;
    DirtyClosureRequest request{};
    if (mode == 2) {
        request.changedShapes = {changed, changedCount};
        request.firstPatch = {result, count};
        result += count;
    } else (mode ? request.changedTransformSlots : request.changedVisibilitySlots) = {changed, changedCount};
    request.scope = {reinterpret_cast<u8*>(result), count};
    std::vector<u32> dirty;
    return computeDirtyReplicaClosure({rows, count}, request, dirty);
}

// One aligned record: [base meshes/curves/faces, count, grid, spacing, radius,
// angle], then one aggregate per nonempty direct source with its world and
// pivot for Cloners. Publish the layout and canceled bases only on success.
FRAME_WASM_EXPORT uint32_t frame_wasm_replica_plan_v1(double* data, uint32_t families, uint32_t mode) {
    using namespace frame::editor::replica;
    const bool cloner = mode != 1u;
    const u32 rowWords = cloner ? 35u : 3u;
    if (!data || mode > 3u || (!cloner && families > 1u) ||
        !readableRange(data, 12u + u64(families) * rowWords, sizeof(double), alignof(double))) {
        setLastError("Invalid replica family table");
        return 0u;
    }
    const auto fail = [](u32 code) {
        setLastError(evalErrorMessage(EvalStatus::CapacityOverflow, code));
        return 2u;
    };
    for (u32 i = 0; i < 7u; ++i) {
        if (!(data[i] >= 0.0 && data[i] <= UINT32_MAX && data[i] == std::floor(data[i]))) {
            setLastError("Cloner placements exceed the JavaScript array length");
            return 2u;
        }
    }
    ReplicaLayout total{u32(data[0]), u32(data[1]), u32(data[2])};
    u32 count = u32(data[3]), error = 0;
    if (mode == 0u || mode == 2u) {
        ClonerSpec spec;
        spec.mode = static_cast<ClonerMode>(mode);
        spec.count = count;
        spec.countX = u32(data[4]);
        spec.countY = u32(data[5]);
        spec.countZ = u32(data[6]);
        std::copy_n(data + 7, 3, spec.spacingMm);
        spec.radiusMm = data[10];
        spec.endAngleDeg = data[11];
        if (checkClonerCapacity(spec, count, error) != EvalStatus::Ok) return fail(error);
    }
    for (u32 i = 0; i < families; ++i) {
        double* row = data + 12 + size_t(i) * rowWords;
        for (u32 j = 0; j < 3u; ++j) {
            if (!(row[j] >= 0.0 && row[j] < 0x1p53 && row[j] == std::floor(row[j]))) {
                setLastError(j == 2u ? "Native occurrence faces exceed 32-bit viewport IDs" :
                                          "Native occurrences exceed the JavaScript array length");
                return 2u;
            }
        }
        if (!planReplicaFamily(total, {u64(row[0]), u64(row[1]), u64(row[2])}, count, i, families, error))
            return fail(error);
        if (cloner) {
            Mat4d world, pivot;
            std::memcpy(world.m, row + 3, sizeof(world.m));
            std::memcpy(pivot.m, row + 19, sizeof(pivot.m));
            const Mat4d cancel = clonerFamilyPivotCanceledFrame(world, pivot);
            for (const f64 v : cancel.m) if (!std::isfinite(v)) {
                setLastError("Cloner occurrence transform is not finite");
                return 0u;
            }
            std::memcpy(row + 3, cancel.m, sizeof(cancel.m));
        }
    }
    if (total.meshes + total.curves - u64(data[0]) - u64(data[1]) > kMaxArrayLen) {
        setLastError("Native occurrences exceed the JavaScript array length");
        return 2u;
    }
    data[0] = static_cast<double>(total.meshes);
    data[1] = static_cast<double>(total.curves);
    data[2] = static_cast<double>(total.faces);
    data[3] = count;
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_symmetry_placements(uint32_t axisMask, double* matrices16) {
    using namespace frame::editor::replica;
    if (axisMask > 7u || !matrices16) return 0;
    SymmetrySpec spec{};
    spec.axisMask = static_cast<u8>(axisMask);
    spec.keepOriginal = 1u;
    Mat4d mirrors[8];
    const u32 count = buildSymmetryMirrors(spec, mirrors);
    if (!readableRange(matrices16, count, 16 * sizeof(double), alignof(double))) return 0;
    for (u32 i = 0; i < count; ++i)
        std::memcpy(matrices16 + i * 16, mirrors[i].m, sizeof(mirrors[i].m));
    return count;
}

// Borrow one aligned region: origin[3], world -> inverse[16 * n], display inputs -> ObjectFrame[32 * n].
// The host publishes neither output until every input in the batch has been accepted.
FRAME_WASM_EXPORT uint32_t frame_wasm_pack_object_frames_v1(double* data, uint32_t count) {
    if (!data || !readableRange(data, 3u + uint64_t(count) * 32u, sizeof(double), alignof(double))) {
        setLastError("Invalid ObjectFrame batch");
        return 0;
    }
    auto* matrices = data + 3;
    auto* words = reinterpret_cast<uint32_t*>(matrices + size_t(count) * 16);
    for (u32 i = 0; i < count; ++i, matrices += 16, words += 32) {
        Mat4d world{}, inverse{};
        std::memcpy(world.m, matrices, sizeof(world.m));
        const u32 color = words[0], flags = words[1];
        if (!editor::replica::packWebGpuObjectFrame(world, data, color, flags & 1u, flags & 2u, 0u,
                                                   words, &inverse)) {
            setLastError("Singular or non-finite ObjectFrame matrix");
            return 0;
        }
        std::memcpy(matrices, inverse.m, sizeof(inverse.m));
    }
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_replica_pick_v1(double* frames, uint32_t owner, uint32_t source) {
    using namespace frame::editor::replica;
    if (!frames || !readableRange(frames, 32u, sizeof(double), alignof(double))) {
        setLastError("Invalid replica pick frames");
        return 0u;
    }
    Mat4d occurrence, original;
    std::memcpy(occurrence.m, frames, sizeof(occurrence.m));
    std::memcpy(original.m, frames + 16, sizeof(original.m));
    PickResolution result;
    if (!resolvePickOccurrence(owner, source, occurrence, &original, result)) {
        setLastError("Replica pick conjugation failed");
        return 0u;
    }
    std::memcpy(frames, result.sourceToOccurrence.m, sizeof(result.sourceToOccurrence.m));
    frames[16] = result.selectedSlot;
    frames[17] = result.isSymmetryOccurrence ? 1.0 : 0.0;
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
    if (!ptr || bytes < 28u || !readableRange(ptr, bytes)) {
        setLastError("Invalid splineEditPlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t op = 0u, flags = 0u, elemModeRaw = 0u, subOp = 0u;
    double scalarParam = 0.0;
    uint32_t vertexCount = 0u, segCount = 0u, cellCount = 0u;
    if (!r.tag("SEP2") || !r.u8v(op) || !r.u8v(flags) || !r.u8v(elemModeRaw) || !r.u8v(subOp) ||
        !r.f64v(scalarParam) || !r.u32v(vertexCount) || !r.u32v(segCount) || !r.u32v(cellCount) ||
        op == 0u || op > 6u || elemModeRaw > 3u) {
        setLastError("Malformed SEP2 header");
        return 0u;
    }
    const bool menu = op == 2u, border = op == 6u;
    const uint64_t topoBytes = uint64_t(segCount) * (menu ? 56 : border ? 9 : 8) + (menu ? vertexCount : 0u);
    if (topoBytes > r.len - r.pos) {
        setLastError("Malformed SEP2 topology counts");
        return 0u;
    }
    std::vector<std::array<uint32_t, 2>> segEnds(segCount);
    static_assert(sizeof(segEnds[0]) == 8);
    if (segCount) {
        std::memcpy(segEnds.data(), ptr + r.pos, segCount * 8u);
        r.pos += segCount * 8u;
    }
    std::vector<uint8_t> segFlags, vertFreeFlags;
    if (menu) {
        const auto handles = [&] {
            std::array<frame::Vec3d, 2> pair;
            static_assert(sizeof(pair) == 48);
            std::memcpy(pair.data(), ptr + r.pos, sizeof(pair));
            r.pos += sizeof(pair);
            return handleFlags(pair[0], pair[1]);
        };
        segFlags.reserve(segCount);
        for (uint32_t i = 0; i < segCount; ++i) segFlags.push_back(static_cast<uint8_t>(handles() << 1));
        vertFreeFlags.reserve(vertexCount);
        for (uint32_t i = 0; i < vertexCount; ++i) {
            uint8_t present;
            if (!r.u8v(present) || present > 1 || (present && !r.rem(48))) {
                setLastError("Malformed SEP2 free handles");
                return 0u;
            }
            vertFreeFlags.push_back(present ? static_cast<uint8_t>(4u | handles()) : 0u);
        }
    } else if (border) {
        segFlags.assign(ptr + r.pos, ptr + r.pos + segCount);
        r.pos += segCount;
    }
    std::vector<uint32_t> cellOffsets, cellEdges;
    if (cellCount > 0u) {
        if (cellCount == UINT32_MAX || !r.canCount(cellCount + 1u, 4u)) {
            setLastError("Malformed SEP2 cell offsets");
            return 0u;
        }
        cellOffsets.resize(static_cast<size_t>(cellCount) + 1u);
        std::memcpy(cellOffsets.data(), r.ptr + r.pos, cellOffsets.size() * 4u);
        r.pos += cellOffsets.size() * 4u;
        const uint32_t totalCellEdges = cellOffsets.back();
        if (!r.canCount(totalCellEdges, 4u)) {
            setLastError("Malformed SEP2 cell edges");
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
        setLastError("Malformed SEP2 request arrays");
        return 0u;
    }
    reqH.resize(nReqH);
    for (uint32_t i = 0; i < nReqH; ++i) {
        if (!r.u32v(reqH[i].index) || !r.u8v(reqH[i].kind)) {
            setLastError("Malformed SEP2 handle array");
            return 0u;
        }
    }
    if (!r.u32Vec(selV) || !r.u32Vec(selS) || !r.u32Vec(selC) || r.pos != r.len) {
        setLastError("Malformed SEP2 selection arrays");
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

    switch (op) {
    case 1u: { // Tangents
        TangentOpPlan plan{};
        status = planSplineTangents(topo, subOp, reqV, reqH, plan, &err);
        outV = std::move(plan.vertices);
        break;
    }
    case 2u: { // TangentMenu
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
    }

    U4oBinWriter w;
    w.tag("SEPO");
    w.u32v(static_cast<uint32_t>(status));
    w.u32v(outFlags);
    w.str(err);
    w.u32List(outV);
    w.u32List(outS);
    w.u32List(outC);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_patch_remap_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::spline_ops;
    setLastError("");
    if (!ptr || bytes < 16u || !readableRange(ptr, bytes)) {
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
    if (!ptr || bytes < 8u || !readableRange(ptr, bytes)) {
        setLastError("Invalid meshEditPlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t subOp = 0u, flags = 0u, p1 = 0u, p2 = 0u;
    if (!r.tag("MEP1") || !r.u8v(subOp) || !r.u8v(flags) || !r.u8v(p1) || !r.u8v(p2) || (subOp != 0u && subOp != 2u)) {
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
    if (!ptr || !readableRange(ptr, bytes)) {
        setLastError("Invalid clearancePlan input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t flags = 0u;
    ClearanceQueryOptions in{};
    if (!r.tag("CLP3") || !r.u8v(flags) || (flags & ~15u) ||
        !r.f64v(in.direction.x) || !r.f64v(in.direction.y) || !r.f64v(in.direction.z) ||
        !r.f64v(in.travelMin) || !r.f64v(in.travelMax) || !r.f64v(in.clearanceMargin) || !r.f64v(in.tolerance)) {
        setLastError("Malformed CLP3 header");
        return 0u;
    }
    if (flags & 8u) {
        uint32_t n = 0;
        if (!r.u32v(n) || !r.rem(n)) { setLastError("Malformed CLP3 mode"); return 0u; }
        const std::string_view mode{reinterpret_cast<const char*>(r.ptr + r.pos), n};
        if (const auto* error = in.setMode(mode)) { setLastError(error); return 0u; }
        r.pos += n;
    }
    in.hasDirection  = (flags & 1u) != 0u;
    in.hasSweep      = (flags & 2u) != 0u;
    in.sameSingleton = (flags & 4u) != 0u;

    // A query without exclusions ends in three zero counts. It allocates no exclusion storage.
    ExpansionBudget budget{r.len - r.pos > 3 * sizeof(uint32_t) ? ExpansionBudget::remainingBytes() : 0};
    uint32_t nExId = 0u, nExPair = 0u, nExRaw = 0u;
    if (!r.u32v(nExId) || !r.canCount(nExId, 4u)) { setLastError("Malformed CLP3 excludedIds"); return 0u; }
    if (!budget.reserve(in.excludedIds, nExId)) { setLastError("Invalid clearance id count"); return 0u; }
    in.excludedIds.resize(nExId);
    for (uint32_t i = 0; i < nExId; ++i) if (!r.str(in.excludedIds[i])) { setLastError("Malformed CLP3 id"); return 0u; }
    if (!r.u32v(nExPair) || !r.canCount(nExPair, 8u)) { setLastError("Malformed CLP3 excludedPairs"); return 0u; }
    if (!budget.reserve(in.excludedPairTuples, nExPair)) { setLastError("Invalid clearance pair count"); return 0u; }
    in.excludedPairTuples.resize(nExPair);
    for (uint32_t i = 0; i < nExPair; ++i) {
        if (!r.str(in.excludedPairTuples[i].first) || !r.str(in.excludedPairTuples[i].second)) {
            setLastError("Malformed CLP3 pair");
            return 0u;
        }
    }
    if (!r.u32v(nExRaw) || !r.canCount(nExRaw, 4u)) { setLastError("Malformed CLP3 raw pairs"); return 0u; }
    if (!budget.reserve(in.excludedPairRaw, nExRaw)) { setLastError("Invalid clearance raw pair count"); return 0u; }
    in.excludedPairRaw.resize(nExRaw);
    for (uint32_t i = 0; i < nExRaw; ++i) if (!r.str(in.excludedPairRaw[i])) { setLastError("Malformed CLP3 raw pair"); return 0u; }

    if (r.pos != r.len) { setLastError("Unexpected clearance plan data"); return 0u; }
    auto plan = std::make_unique<ClearanceQueryPlan>();
    std::string err;
    if (planClearanceQuery(in, *plan, &err) != QueryPlanStatus::Ok) {
        setLastError(std::move(err));
        return 0u;
    }
    // Only the GPU frame and the need for surface readback leave the core.
    // The byte handle owns all typed options through asynchronous collection.
    U4oBinWriter w;
    w.data.reserve(1 + (plan->hasDirection ? sizeof(plan->projectionMat.m) : 0));
    w.u8v((plan->hasDirection ? 1u : 0u) | (plan->needSurfaces ? 2u : 0u));
    if (plan->hasDirection) for (const auto v : plan->projectionMat.m) w.f64v(v);
    const auto handle = storeBytesResult(std::move(w.data));
    *clearancePlanSlot(handle) = std::move(plan);
    return handle;
}

// =============================================================================
// Stage U14a: Portable C++23 FrameValue codec ABI (shared across Desktop & WASM)
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_fv_encode_v1(uint32_t flags, uint32_t ptr, uint32_t len) {
    setLastError({});
    if ((flags & ~1u) != 0u) {
        setLastError("frame_wasm_fv_encode_v1: unsupported flags");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ptr));
    if (len == 0u || !raw || !readableRange(raw, len, 1u)) {
        setLastError("frame_wasm_fv_encode_v1: unreadable stream");
        return 0u;
    }
    std::vector<uint8_t> out;
    std::string err;
    const auto encFlags = static_cast<frame::hash::ValueEncodeFlags>(flags);
    if (!frame::hash::encodeFrameValueStream({raw, len}, encFlags, out, &err)) {
        setLastError(err.empty() ? "Invalid HASH value" : err);
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fv_decode_v1(uint32_t ptr, uint32_t len) {
    setLastError({});
    const auto* raw = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ptr));
    if (len == 0u || !raw || !readableRange(raw, len, 1u)) {
        setLastError("Truncated HASH value");
        return 0u;
    }
    frame::hash::FrameValue val;
    std::string err;
    if (!frame::hash::decodeFrameValue(std::span<const uint8_t>(raw, len), val, &err)) {
        setLastError(err.empty() ? "Invalid HASH value" : err);
        return 0u;
    }
    std::vector<uint8_t> tape;
    if (!frame::hash::flattenFrameValueToTape(val, tape)) {
        setLastError("Failed to flatten FrameValue tape");
        return 0u;
    }
    return storeBytesResult(std::move(tape));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fv_strings_v1(uint32_t ptr, uint32_t len) {
    setLastError({});
    const auto* raw = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ptr));
    if (len == 0u || !raw || !readableRange(raw, len, 1u)) {
        setLastError("Truncated HASH value");
        return 0u;
    }
    std::vector<std::string> strings;
    std::string err;
    if (!frame::hash::extractFrameValueStrings(std::span<const uint8_t>(raw, len), strings, &err)) {
        setLastError(err.empty() ? "Invalid HASH value" : err);
        return 0u;
    }
    std::vector<uint8_t> out;
    frame::hash::encodeFrameValueStringList(strings, out);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// Stage U14a: Shared Plant Foliage, MTL Parser, and Binary PLY/VTK Writers
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_foliage_shapes_v1(
    uint32_t presetIdx, double dayOfYear, double coniferShape,
    double density, double leafSlenderness, double twigThickness) {
    setLastError({});
    if (presetIdx >= static_cast<uint32_t>(frame::plants::PlantPreset::Count)) {
        setLastError("frame_wasm_plant_foliage_shapes_v1: invalid preset");
        return 0u;
    }
    frame::plants::PlantParams p{};
    p.preset          = static_cast<frame::plants::PlantPreset>(presetIdx);
    p.dayOfYear       = dayOfYear;
    p.coniferShape    = coniferShape;
    p.density         = density;
    p.leafSlenderness = leafSlenderness;
    p.twigThickness   = twigThickness;
    const std::vector<float> shapes = frame::plants::generateCanopyFoliageShapes(p);
    std::vector<uint8_t> out(shapes.size() * sizeof(float));
    if (!shapes.empty()) std::memcpy(out.data(), shapes.data(), out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_garden_png_v1(
    uint32_t presetIdx, double dayOfYear, double density) {
    setLastError({});
    if (presetIdx >= static_cast<uint32_t>(frame::plants::PlantPreset::Count)) {
        setLastError("frame_wasm_plant_garden_png_v1: invalid preset");
        return 0u;
    }
    frame::plants::PlantParams p{};
    p.preset    = static_cast<frame::plants::PlantPreset>(presetIdx);
    p.dayOfYear = dayOfYear;
    p.density   = density;
    std::vector<uint8_t> png = frame::plants::generateGardenFoliagePng(p);
    return storeBytesResult(std::move(png));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_write_indexed_mesh_v1(
    uint32_t op, uint32_t flags, uint32_t ptr, uint32_t len) {
    setLastError({});
    const bool vtk = (flags & 1u) != 0u;
    const auto* raw = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_write_indexed_mesh_v1: unreadable payload");
        return 0u;
    }
    U4oBinReader r{raw, len, 0u};
    std::vector<uint8_t> out;
    std::string err;
    if (op == 0u) { // Header: u64 vertices + u64 triangles
        uint64_t verts = 0, tris = 0;
        if (r.len - r.pos < 16u) { setLastError("Indexed mesh header: truncated"); return 0u; }
        std::memcpy(&verts, raw, 8u);
        std::memcpy(&tris, raw + 8u, 8u);
        if (!frame::io::writeIndexedMeshHeader(vtk, verts, tris, out, &err)) {
            setLastError(err.empty() ? "Export geometry exceeds index limits" : err);
            return 0u;
        }
        return storeBytesResult(std::move(out));
    }
    if (op == 1u) { // VTK POLYGONS header: u32 triangles
        uint32_t tris = 0u;
        if (!r.u32v(tris) || r.pos != r.len) { setLastError("VTK polygons header: malformed"); return 0u; }
        frame::io::writeIndexedMeshVtkPolygonsHeader(tris, out);
        return storeBytesResult(std::move(out));
    }
    if (op == 2u) { // Vertices: u8 hasWorld + [16*f64 world] + u32 count + count*3*f32 xyz
        uint8_t hasWorld = 0u;
        uint32_t count = 0u;
        if (!r.u8v(hasWorld) || hasWorld > 1u) { setLastError("Indexed mesh verts: malformed"); return 0u; }
        double world[16]{};
        if (hasWorld) {
            for (int k = 0; k < 16; ++k) if (!r.f64v(world[k])) { setLastError("Indexed mesh verts: world truncated"); return 0u; }
        }
        if (!r.u32v(count) || (r.len - r.pos) != static_cast<size_t>(count) * 12u) {
            setLastError("Indexed mesh verts: size mismatch");
            return 0u;
        }
        std::vector<float> xyz(static_cast<size_t>(count) * 3u);
        if (!xyz.empty()) std::memcpy(xyz.data(), raw + r.pos, xyz.size() * 4u);
        if (!frame::io::writeIndexedMeshVertices(vtk, xyz, hasWorld ? world : nullptr, out, &err)) {
            setLastError(err.empty() ? "PLY coordinate exceeds Float32 range" : err);
            return 0u;
        }
        return storeBytesResult(std::move(out));
    }
    if (op == 3u) { // Faces: u32 baseVertex + u8 flipWinding + u32 triCount + triCount*3*u32 indices
        uint32_t baseVertex = 0u, triCount = 0u;
        uint8_t flip = 0u;
        if (!r.u32v(baseVertex) || !r.u8v(flip) || flip > 1u || !r.u32v(triCount) ||
            (r.len - r.pos) != static_cast<size_t>(triCount) * 12u) {
            setLastError("Indexed mesh faces: malformed");
            return 0u;
        }
        std::vector<uint32_t> idx(static_cast<size_t>(triCount) * 3u);
        if (!idx.empty()) std::memcpy(idx.data(), raw + r.pos, idx.size() * 4u);
        frame::io::writeIndexedMeshFaces(vtk, idx, baseVertex, flip != 0u, out);
        return storeBytesResult(std::move(out));
    }
    setLastError("frame_wasm_write_indexed_mesh_v1: unknown op");
    return 0u;
}

// =============================================================================
// Wave 2A: Shared Portable HTML Player Packager ABI (zero JSON parsing of blobs)
// =============================================================================
// Input packet (magic "HPL1", 8-byte header):
//   [0..3]  char[4] "HPL1"
//   [4]     u8      op        (0 = inspect + pack document, 1 = inspect template only)
//   [5]     u8      flags     (reserved, must be 0)
//   [6..7]  u16     reserved  (must be 0)
//
// op == 1 (Inspect only):
//   str     sourceHtml        (u32 byteLen + UTF-8 bytes)
//   Success output handle: "HPLO" + u32 headInsertPos + u32 headEndPos + u8 flags
//                          (bit 0 = hasBootstrap, bit 1 = hasPolicy).
//
// op == 0 (Inspect + Pack):
//   str     sourceHtml        (borrowed UTF-8 view, zero copy)
//   str     sceneName         (UTF-8, e.g. "scene.hash")
//   str     sourceURL         (UTF-8, empty => "https://frame.local/index.html")
//   str     linksJson         (UTF-8 pre-encoded JSON or empty => "null")
//   str     bootstrapOverride (UTF-8, empty => extract from sourceHtml)
//   str     policyOverride    (UTF-8, empty => extract from sourceHtml)
//   u32     blobCount         (>= 1; index 0 = scene HASH blob with empty path)
//   blobCount times:
//     str   path              (empty for index 0; relative path for index >= 1)
//     str   mime              (optional MIME override; empty => inferred)
//     bytes data              (u32 byteLen + raw bytes, borrowed span, zero copy)
//   Success output handle: raw UTF-8 HTML Player document bytes.
//
// Failure (both ops): sets last error via setLastError and returns 0.
FRAME_WASM_EXPORT uint32_t frame_wasm_html_player_pack_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::io::html_player;
    setLastError({});
    if (!ptr || bytes < 8u || !readableRange(ptr, bytes)) {
        setLastError("Invalid HTML Player pack input");
        return 0u;
    }
    U4oBinReader r{ptr, bytes, 0u};
    uint8_t op = 0u, flags = 0u, rsv0 = 0u, rsv1 = 0u;
    if (!r.tag("HPL1") || !r.u8v(op) || !r.u8v(flags) || !r.u8v(rsv0) || !r.u8v(rsv1) ||
        op > 1u || flags != 0u || rsv0 != 0u || rsv1 != 0u) {
        setLastError("Malformed HPL1 header");
        return 0u;
    }

    std::string_view sourceHtml;
    if (!r.strView(sourceHtml)) {
        setLastError("Malformed HPL1 sourceHtml");
        return 0u;
    }

    if (op == 1u) {
        if (r.pos != r.len) {
            setLastError("Trailing bytes in HPL1 inspect request");
            return 0u;
        }
        TemplateInfo tpl{};
        std::string err;
        if (!inspectTemplate(sourceHtml, tpl, &err)) {
            setLastError(err.empty() ? "Invalid HTML Player template" : std::move(err));
            return 0u;
        }
        U4oBinWriter w;
        w.data.reserve(13u);
        w.tag("HPLO");
        w.u32v(static_cast<uint32_t>(tpl.headInsertPos));
        w.u32v(static_cast<uint32_t>(tpl.headEndPos));
        w.u8v((tpl.bootstrap.empty() ? 0u : 1u) | (tpl.policy.empty() ? 0u : 2u));
        return storeBytesResult(std::move(w.data));
    }

    PackOptions opts{};
    if (!r.str(opts.sceneName) || !r.str(opts.sourceURL) || !r.str(opts.linksJson) ||
        !r.str(opts.bootstrapOverride) || !r.str(opts.policyOverride)) {
        setLastError("Malformed HPL1 options");
        return 0u;
    }
    uint32_t blobCount = 0u;
    if (!r.u32v(blobCount) || blobCount == 0u || !r.canCount(blobCount, 12u)) {
        setLastError("Malformed HPL1 blob table");
        return 0u;
    }

    std::vector<PackedBlobRef> blobs;
    if (!ExpansionBudget::forRequest(static_cast<u64>(blobCount) * sizeof(PackedBlobRef)).reserve(blobs, blobCount)) {
        setLastError("Insufficient storage for HPL1 blob table");
        return 0u;
    }
    for (uint32_t i = 0u; i < blobCount; ++i) {
        PackedBlobRef ref{};
        uint32_t dataLen = 0u;
        if (!r.str(ref.path) || !r.str(ref.mime) || !r.u32v(dataLen) || !r.rem(dataLen)) {
            setLastError("Malformed HPL1 blob entry");
            return 0u;
        }
        ref.bytes = std::span<const u8>(r.ptr + r.pos, dataLen);
        r.pos += dataLen;
        blobs.push_back(std::move(ref));
    }
    if (r.pos != r.len) {
        setLastError("Trailing bytes in HPL1 pack request");
        return 0u;
    }

    TemplateInfo tpl{};
    std::string err;
    if (!inspectTemplate(sourceHtml, tpl, &err)) {
        setLastError(err.empty() ? "Invalid HTML Player template" : std::move(err));
        return 0u;
    }
    std::vector<u8> outHtml;
    if (!packDocument(sourceHtml, tpl, opts, blobs, outHtml, &err)) {
        setLastError(err.empty() ? "HTML Player packaging failed" : std::move(err));
        return 0u;
    }
    return storeBytesResult(std::move(outHtml));
}
