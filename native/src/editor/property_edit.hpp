#pragma once

#include "core/types.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::property {

enum Bit : u32 {
    Visible = 1,
    Enabled = 2,
    Name    = 4,
    Camera  = 8,
};

inline constexpr u32 kFlagMask   = Visible | Enabled;
inline constexpr u32 kEditMask   = Visible | Enabled | Name;
inline constexpr u32 kBatchMagic = 0x01425046u; // "FPB\x01" little-endian

struct PropertyState {
    u32 flags = Visible | Enabled;
    std::string_view name;
};

struct PropertyRequest {
    Guid128 owner{};
    u32 beforeFlags = 0; // Visible | Enabled | Camera
    u32 mask = 0;        // Visible | Enabled | Name
    u32 afterFlags = 0;  // Visible | Enabled
    std::string_view beforeName;
    std::string_view afterName;
};

struct PropertyEdit {
    Guid128 owner{};
    u32 mask = 0;        // non-zero subset of kEditMask
    u32 beforeFlags = 0; // subset of mask & kFlagMask
    u32 afterFlags = 0;  // complement of beforeFlags on mask & kFlagMask
    std::string beforeName;
    std::string afterName;
};

struct PropertyBatch {
    std::vector<PropertyEdit> edits;

    bool empty() const noexcept { return edits.empty(); }
    u32 summaryMask() const noexcept;
    bool touchesEnabled() const noexcept { return (summaryMask() & Enabled) != 0; }
    u64 heapBytes() const noexcept;
};

struct PropertyTarget {
    Guid128 owner{};
    u32 mask = 0;
    u32 flags = 0;
    std::string_view name;
};

struct PaintRow {
    Guid128 owner{};
    bool before = false;
    bool current = false;
};

enum class PlanStatus : u32 {
    Ok = 0,
    InvalidInput,
    InvalidName,
};

// Coalesce duplicate owners in request order, validate authored names, resolve
// competing Camera Enable ownership, and drop unchanged fields. An empty output
// batch means the request is a no-op and must not push Undo or discard Redo.
PlanStatus planPropertyEdits(std::span<const PropertyRequest> requests, PropertyBatch& out);

// Validate bidirectional invariants on one property journal record.
bool validPropertyEdit(const PropertyEdit& edit);

// Check live or projected state against the expected endpoint (after on Undo,
// before on Redo) and emit the exact target fields to publish without side effects.
bool resolvePropertyEdit(const PropertyEdit& edit, const PropertyState& current,
                         bool inverse, PropertyTarget& target);

// Resolve a live flag-paint gesture into either the committed net PropertyBatch
// (commit=true) or the exact rollback writes restoring every touched row
// (commit=false). Preserves the first captured initial value per owner.
bool finishPropertyPaint(bool enable, std::span<const PaintRow> rows,
                         bool commit, PropertyBatch& out);

// Compact immutable binary wire representation shared by the WASM journal and tests.
bool encodePropertyBatch(const PropertyBatch& batch, std::vector<u8>& out);
bool decodePropertyBatch(std::span<const u8> bytes, PropertyBatch& out);

} // namespace frame::editor::property
