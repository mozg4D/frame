#include "editor/stock_layout.hpp"
#include "editor/command_bus.hpp"
#include "geometry/stock_audit.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace frame::editor {

StockRow stockRow(EntityKind kind, bool enabled, u32 source) {
    StockRow row{};
    switch (kind) {
        case EntityKind::Group: row.flags = StockRow::Group; break;
        case EntityKind::Spline: case EntityKind::ParamSpline: row.flags = StockRow::Profile; break;
        case EntityKind::Extrude: case EntityKind::Lathe: case EntityKind::Sweep:
        case EntityKind::SplinePatch: row.flags = StockRow::Generator; break;
        case EntityKind::Instance:
            row.flags = StockRow::Instance;
            row.source = source;
            break;
        default: break;
    }
    if (!enabled) row.flags |= StockRow::Disabled;
    return row;
}

bool StockLayout::project(std::span<BrowserNode> tree, std::span<StockRow> stock,
                          std::span<const u32> roots, bool discover) {
    using R = StockRead;
    constexpr u32 none = kInvalidU32;
    std::vector<BrowserRow> rows(tree.size());
    const auto count = projectStock(tree, stock, rows, roots, discover);
    if (count == none) return false;
    reads_.clear();
    sheets_.clear();
    pivots_.clear();
    sheets_.reserve(count);
    // Reuse the consumer scratch for the last sheet with a free copy.
    for (auto& s : stock) s.lastProfile = none;
    // Reuse the Browser projection scratch after hierarchy and use resolution.
    for (auto& n : tree) n.flags = none;
    auto request = [&](u32 slot, u32 fields) {
        auto& index = tree[slot].flags;
        if (index == none) {
            index = static_cast<u32>(reads_.size());
            reads_.push_back({slot, fields});
        } else reads_[index].fields |= fields;
        return index;
    };
    for (u32 i = 0; i < count; ++i) {
        const u32 root = rows[i].denseSlot;
        auto& sheet = sheets_.emplace_back();
        sheet.owner = request(root, R::Identity | R::Placement | R::Cage);
        for (u32 c = tree[root].first; c != none; c = tree[c].next) {
            const auto& row = stock[c];
            if (!(row.flags & StockRow::Placed)) continue;
            auto& part = sheet.parts.emplace_back();
            part.owner = request(c, R::Identity | R::Placement);
            part.profile = request(row.profile, R::Cage);
            part.anchor = none;
            if (row.flags & StockRow::Instance) {
                // Cancel each source pivot, starting with the innermost one.
                // A shared suffix is recorded and inverted just once.
                const size_t base = pivots_.size();
                for (u32 p = row.source; p != none; p = stock[p].source) {
                    const auto key = request(p, 0);
                    if (part.anchor == none) part.anchor = key;
                    if (reads_[key].fields & R::Pivot) break;
                    reads_[key].fields |= R::Pivot;
                    pivots_.push_back({key, p == row.profile ? none : request(stock[p].source, 0)});
                    if (p == row.profile) break;
                }
                std::reverse(pivots_.begin() + base, pivots_.end());
            }
            if (row.firstUse == none) stock[row.profile].lastProfile = root;
        }
        // Only generators with an available copy on this sheet need a draw count.
        for (auto& part : sheet.parts) {
            const auto& row = stock[reads_[part.owner].slot];
            const bool hasCopies = stock[row.profile].lastProfile == root;
            for (u32 k = row.firstUse; k != none; k = stock[k].nextUse) {
                const u32 user = stock[k].consumer;
                const bool repeat = hasCopies && (stock[user].flags & StockRow::Generator);
                part.consumers.push_back(request(user, repeat ? R::Identity | R::Occurrences : R::Identity));
            }
        }
    }
    return true;
}

// A repeated solid can use another placement of its own profile. Preserve
// scale and shear while allowing translation, rotation and reflection.
static bool sameBlank(const Mat4d& a, const Mat4d& b) {
    const auto column = [](const Mat4d& m, unsigned i) {
        auto* v = m.m + 4 * i;
        return Vec3d{v[0], v[1], v[2]};
    };
    for (unsigned i = 0; i < 3; ++i) {
        const auto x = column(a, i), y = column(b, i);
        for (unsigned j = 0; j <= i; ++j) {
            const auto u = column(a, j), v = column(b, j);
            const f64 error = 64 * std::numeric_limits<f64>::epsilon() * length(x) * length(u);
            if (!(std::abs(dot(x, u) - dot(y, v)) <= error)) return false;
        }
    }
    return true;
}

CommandResult StockLayout::audit(std::span<StockData> data, f64 scale, f64 cutter, f64 edge, bool checkEdge) const {
    if (data.size() != reads_.size()) return {false, "Incomplete stock data", {}, "INVALID_ARGUMENT"};
    for (const auto [owner, source] : pivots_) {
        Mat4d local;
        if (!Mat4d::tryInverseAffine(data[owner].pivot, local))
            return {false, "Singular stock Instance pivot", {}, "INVALID_ARGUMENT"};
        data[owner].pivot = source == kInvalidU32 ? local : Mat4d::mul(local, data[source].pivot);
    }
    std::vector<stock_audit::StockSheetInput> inputs;
    inputs.reserve(sheets_.size());
    std::vector<u32> first, next, placementIndex;
    auto usable = [](const auto* cage) { return cage && !cage->vertices.empty() && !cage->segments.empty(); };
    for (const auto& sheet : sheets_) {
        const auto& src = data[sheet.owner];
        if (!usable(src.cage)) continue;
        auto& input = inputs.emplace_back();
        input.id = src.id;
        input.name = src.name;
        input.worldMatrix = src.world;
        input.coordScale = scale;
        input.sheetCage = src.cage;
        input.contours.reserve(sheet.parts.size());
        placementIndex.clear();
        bool repeated = false;
        for (const auto& part : sheet.parts) {
            const auto& placement = data[part.owner];
            const auto* cage = data[part.profile].cage;
            if (!usable(cage)) continue;
            auto& contour = input.contours.emplace_back();
            contour.id = placement.id;
            contour.name = placement.name;
            contour.worldMatrix = part.anchor == kInvalidU32 ? placement.world : Mat4d::mul(placement.world, data[part.anchor].pivot);
            contour.cage = cage;
            contour.coordScale = scale;
            contour.consumerIds.reserve(part.consumers.size());
            for (u32 use : part.consumers) {
                contour.consumerIds.push_back(data[use].id);
                repeated |= data[use].occurrences > 1;
            }
            placementIndex.push_back(static_cast<u32>(&part - sheet.parts.data()));
        }
        if (!repeated) continue;
        // Honour explicit consumers first. Reserve remaining equal blanks in
        // authored order, never inferring links from part names or proximity.
        const auto count = input.contours.size();
        if (first.empty()) first.resize(data.size(), kInvalidU32);
        next.resize(count);
        for (u32 i : placementIndex) first[sheet.parts[i].profile] = kInvalidU32;
        for (u32 i = static_cast<u32>(count); i--;) {
            const auto& part = sheet.parts[placementIndex[i]];
            if (part.consumers.empty()) next[i] = std::exchange(first[part.profile], i);
        }
        for (size_t i = 0; i < count; ++i) {
            const auto& part = sheet.parts[placementIndex[i]];
            for (u32 use : part.consumers) {
                u32 demand = data[use].occurrences;
                auto* link = &first[part.profile];
                while (demand > 1 && *link != kInvalidU32) {
                    auto& spare = input.contours[*link];
                    if (!sameBlank(input.contours[i].worldMatrix, spare.worldMatrix)) {
                        link = &next[*link];
                        continue;
                    }
                    spare.consumerIds.push_back(data[use].id);
                    *link = next[*link];
                    --demand;
                }
            }
        }
    }
    auto batch = stock_audit::auditStockBatch(inputs, cutter, edge, checkEdge);
    if (!batch.ok) {
        return {false, batch.error.empty() ? "Stock audit failed" : batch.error, {}, "INVALID_ARGUMENT"};
    }

    using namespace reply;
    const auto& sum = batch.summary;
    auto summary = record({{"sheetCount", sum.sheetCount}, {"sheetAreaMm2", sum.sheetAreaMm2},
        {"installedAreaMm2", sum.installedAreaMm2}, {"spareAreaMm2", sum.spareAreaMm2},
        {"totalUsedAreaMm2", sum.totalUsedAreaMm2}, {"wasteAreaMm2", sum.wasteAreaMm2},
        {"installedYieldPct", sum.installedYieldPct}, {"spareYieldPct", sum.spareYieldPct},
        {"totalYieldPct", sum.totalYieldPct}, {"installedCount", sum.installedCount},
        {"spareCount", sum.spareCount}, {"violationCount", sum.violationCount}});
    const auto violation = [](const auto& v, const stock_audit::StockSheetReport* sheet = nullptr) {
        auto row = object(sheet ? 12 : 10);
        if (sheet) {
            field(row, "sheetId", sheet->id);
            field(row, "sheetName", sheet->name);
        }
        field(row, "kind", v.kind);
        field(row, "idA", v.idA); field(row, "nameA", v.nameA);
        field(row, "idB", v.idB); field(row, "nameB", v.nameB);
        field(row, "gapMm", v.gapMm); field(row, "requiredMm", v.requiredMm);
        field(row, "overlapping", v.overlapping);
        field(row, "pointA", xyz(v.pointA)); field(row, "pointB", xyz(v.pointB));
        return row;
    };
    auto spares = array(batch.spares.size()), violations = array(batch.clearanceViolations.size());
    for (const auto& sp : batch.spares) {
        const auto& r = batch.sheets[sp.sheetIndex];
        const auto& c = r.contours[sp.contourIndex];
        item(spares, record({{"sheetId", r.id}, {"sheetName", r.name}, {"id", c.id}, {"name", c.name},
            {"areaMm2", c.areaMm2}, {"widthMm", c.widthMm}, {"heightMm", c.heightMm}}));
    }
    for (const auto& bv : batch.clearanceViolations) {
        const auto& r = batch.sheets[bv.sheetIndex];
        item(violations, violation(r.clearanceViolations[bv.violationIndex], &r));
    }
    auto result = CommandResult::fields({{"ok", true}, {"units", "mm"}, {"cutterAllowanceMm", batch.cutterAllowanceMm},
        {"edgeAllowanceMm", batch.edgeAllowanceMm}, {"summary", std::move(summary)}, {"sheets", array()},
        {"spares", std::move(spares)}, {"clearanceViolations", std::move(violations)}});
    result.value->bind(result.value->root, "sheets", std::move(batch.sheets), [violation](const auto& r, Value& row) {
        auto contours = array(r.contours.size()), errors = array(r.clearanceViolations.size());
        for (const auto& c : r.contours)
            item(contours, record({{"id", c.id}, {"name", c.name}, {"areaMm2", c.areaMm2},
                {"perimeterMm", c.perimeterMm}, {"widthMm", c.widthMm}, {"heightMm", c.heightMm},
                {"minGapToPeerMm", c.minGapToPeerMm}, {"minGapToEdgeMm", c.minGapToEdgeMm},
                {"consumed", c.consumed}, {"spare", c.spare}, {"outOfBounds", c.outOfBounds},
                {"consumerCount", c.consumerCount}, {"consumerIds", list(c.consumerIds)}}));
        for (const auto& v : r.clearanceViolations) item(errors, violation(v));
        row = record({{"ok", r.ok}, {"error", r.error}, {"id", r.id}, {"name", r.name}, {"sheetAreaMm2", r.sheetAreaMm2},
            {"sheetWidthMm", r.sheetWidthMm}, {"sheetHeightMm", r.sheetHeightMm},
            {"installedAreaMm2", r.installedAreaMm2}, {"spareAreaMm2", r.spareAreaMm2},
            {"totalUsedAreaMm2", r.totalUsedAreaMm2}, {"wasteAreaMm2", r.wasteAreaMm2},
            {"installedYieldPct", r.installedYieldPct}, {"spareYieldPct", r.spareYieldPct},
            {"totalYieldPct", r.totalYieldPct}, {"installedCount", r.installedCount}, {"spareCount", r.spareCount},
            {"cutterAllowanceMm", r.cutterAllowanceMm}, {"edgeAllowanceMm", r.edgeAllowanceMm},
            {"minContourGapMm", r.minContourGapMm}, {"contours", std::move(contours)},
            {"clearanceViolations", std::move(errors)}});
    });
    return result;
}

} // namespace frame::editor
