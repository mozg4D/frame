#pragma once

#include "editor/selection.hpp"
#include "scene/entity_kind.hpp"
#include "core/math.hpp"
#include "geometry/spline_patch.hpp"

#include <span>
#include <string>
#include <vector>

namespace frame::editor {

struct CommandResult;
StockRow stockRow(EntityKind kind, bool enabled, u32 source);

// One read per relevant owner, irrespective of how often it is placed.
// Only the host knows where to borrow a cage or how to access a live pose.
struct StockRead {
    enum Field : u32 { Identity = 1, Placement = 2, Cage = 4, Pivot = 8, Occurrences = 16 };
    u32 slot, fields;
};
struct StockData {
    std::string id, name;
    Mat4d world, pivot;
    const SplineCageData* cage = nullptr;
    u32 occurrences = 0;
};

class StockLayout {
    struct Part {
        u32 owner, profile, anchor;
        std::vector<u32> consumers;
    };
    struct Sheet {
        u32 owner;
        std::vector<Part> parts;
    };
    struct Link { u32 owner, source; };
    std::vector<Link> pivots_;
    std::vector<Sheet> sheets_;
    std::vector<StockRead> reads_;

public:
    bool project(std::span<BrowserNode> tree, std::span<StockRow> stock, std::span<const u32> roots, bool discover);
    std::span<const StockRead> reads() const { return reads_; }
    CommandResult audit(std::span<StockData> data, f64 scale, f64 cutter, f64 edge, bool checkEdge) const;
};

} // namespace frame::editor
