#include <utility>
#include "editor/ungroup.hpp"
#include "editor/selection.hpp"
#include "editor/component_selection.hpp"
#include "core/math.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

uint32_t editHierarchy(HierarchyOp op, std::span<HierarchyRow> rows,
                       std::span<uint32_t> output, std::span<HierarchyWrite> writes) {
    if (rows.size() >= newGroup || output.size() < rows.size() || writes.size() <= rows.size()) return 0;
    if (op == HierarchyOp::Create) {
        if (rows.size() > 1 || (!rows.empty() && (rows[0].role != HierarchyRole::Context ||
            rows[0].parent != noParent))) return 0;
        writes[0] = {newGroup, rows.empty() ? noParent : 0u, noParent};
        return 1;
    }
    const bool adopt = op == HierarchyOp::Adopt;
    uint32_t destination = noParent;
    if (rows.empty() || (!adopt && op != HierarchyOp::Group && op != HierarchyOp::Ungroup)) return 0;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        if (row.parent != noParent && row.parent >= rows.size()) return 0;
        if (adopt) {
            if (row.role == HierarchyRole::Destination && destination == noParent) destination = i;
            else if (row.role != HierarchyRole::Context && row.role != HierarchyRole::Object) return 0;
        } else if (row.role != HierarchyRole::Context && row.role != HierarchyRole::Group &&
                   !(op == HierarchyOp::Group && row.role == HierarchyRole::Object)) return 0;
        row.first = row.next = noParent;
        output[i] = i;
    }

    // Build sibling chains in authored order independent of request order.
    auto indices = output.first(rows.size());
    if (!adopt) std::sort(indices.begin(), indices.end(), [&](uint32_t a, uint32_t b) {
        return rows[a].order != rows[b].order ? rows[a].order < rows[b].order : a < b;
    });
    uint32_t head = noParent;
    for (size_t i = indices.size(); i-- > 0;) {
        auto& row = rows[indices[i]];
        auto& first = row.parent == noParent ? head : rows[row.parent].first;
        row.next = first;
        first = indices[i];
    }

    // An explicitly targeted descendant stays intact inside its lifted
    // branch. Visit even covered paths so a disconnected cycle cannot pass.
    uint32_t visited = 0, count = 0, covering = noParent;
    for (auto at = head; at != noParent;) {
        ++visited;
        if (at == destination && covering != noParent) return 0;
        if (covering == noParent && at != destination && rows[at].role != HierarchyRole::Context) {
            covering = at;
            if (!adopt) output[count++] = at;
        }
        if (rows[at].first != noParent) {
            at = rows[at].first;
            continue;
        }
        while (at != noParent) {
            if (adopt && rows[at].role == HierarchyRole::Object) output[count++] = at;
            if (at == covering) covering = noParent;
            if (rows[at].next != noParent) {
                at = rows[at].next;
                break;
            }
            at = rows[at].parent;
        }
    }
    if (visited != rows.size() || !count) return 0;
    uint32_t size = 0;
    if (op == HierarchyOp::Group || adopt) {
        // Groups use the first Browser row. Generators start at the parent origin.
        writes[size++] = adopt ? HierarchyWrite{newGroup, destination, noParent}
                               : HierarchyWrite{newGroup, rows[output[0]].parent, output[0]};
        for (auto root : output.first(count)) writes[size++] = {root, newGroup, noParent};
    } else {
        for (auto root : output.first(count)) {
            const auto parent = rows[root].parent;
            writes[size++] = {root, noParent, root};
            for (auto child = rows[root].first; child != noParent; child = rows[child].next)
                writes[size++] = {child, parent, root};
        }
    }
    return size;
}

uint32_t duplicateRows(std::span<MoveRow> rows, uint32_t* primary) {
    if (rows.empty() || rows.size() >= newGroup) return 0;
    const auto size = static_cast<uint32_t>(rows.size());
    uint32_t preferred = noParent;
    for (auto& row : rows) {
        if (row.role == RowRole::Primary) {
            if (preferred != noParent) return 0;
            preferred = static_cast<uint32_t>(&row - rows.data());
            row.role = RowRole::Requested;
        }
        if ((row.parent != noParent && row.parent >= size) ||
            (row.role != RowRole::Still && row.role != RowRole::Requested)) return 0;
        row.source = noParent;
    }
    // Thread unfinished paths through source, then unwind from the first
    // resolved ancestor. Completed rows have a final role or the still mark.
    // Issuing indices as we unwind installs parents before children.
    constexpr uint32_t done = noParent - 1;
    const auto moving = [&](uint32_t i) { return i != noParent && rows[i].role != RowRole::Still; };
    uint32_t moved = 0;
    for (uint32_t i = 0; i < size; ++i) {
        uint32_t head = noParent, at = i;
        while (at != noParent && rows[at].source != done && rows[at].role < RowRole::Root) {
            auto& row = rows[at];
            if (row.source != noParent) return 0;
            row.source = head == noParent ? at : head;
            head = at;
            at = row.parent;
        }
        bool covered = moving(at);
        while (head != noParent) {
            auto& row = rows[head];
            if (covered) row.role = RowRole::Descendant;
            else if (row.role == RowRole::Requested) row.role = RowRole::Root;
            covered = moving(head);
            head = row.source == head ? noParent : row.source;
            row.source = covered ? moved++ : done;
        }
    }
    if (primary) *primary = preferred;
    return moved;
}

static uint32_t planDrop(std::span<MoveRow> rows, uint32_t target, int32_t zone, bool copy) {
    if (zone < -1 || zone > 2 ||
        (zone == 2 ? target != noParent : target >= rows.size())) return noParent;
    const auto size = static_cast<uint32_t>(rows.size());
    uint32_t preferred = noParent;
    const auto moved = duplicateRows(rows, &preferred);
    const auto moving = [&](uint32_t i) { return i != noParent && rows[i].role != RowRole::Still; };
    if (!moved || moving(target)) return noParent;
    const auto parent = zone == 2 ? noParent : zone == 0 ? target : rows[target].parent;
    // A drop on the background prepends new objects. Moving existing rows
    // to the background puts them at the end of the document.
    const uint32_t cut = zone == 2 ? (copy ? 0u : size) : target + (zone >= 0);
    uint32_t start = 0;
    if (!copy) for (uint32_t i = 0; i < cut; ++i) if (!moving(i)) ++start;

    // Copies keep every original row. Moves compact the gaps first.
    bool changed = copy;
    uint32_t next = 0, branch = start, first = noParent;
    for (uint32_t i = 0; i < size; ++i) {
        if (!copy) {
            if (next == start) next += moved;
            const auto dest = moving(i) ? branch++ : next++;
            rows[dest].source = i;
            if (i != dest) changed = true;
        }
        if (rows[i].role != RowRole::Root) continue;
        if (first == noParent) first = i;
        if (rows[i].parent != parent) {
            rows[i].parent = parent;
            changed = true;
        }
    }
    if (!changed) return noParent;
    if (copy || preferred == noParent || rows[preferred].role != RowRole::Root) preferred = first;
    rows[preferred].role = RowRole::Primary;
    return cut;
}

bool moveRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {
    return planDrop(rows, target, zone, false) != noParent;
}

uint32_t copyRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {
    return planDrop(rows, target, zone, true);
}

bool writeRowOrder(std::span<RowWrite> writes, std::span<RowPlacement> inverse, uint32_t count) {
    if (writes.empty() || writes.size() > count || inverse.size() != writes.size() || count >= newGroup)
        return false;
    for (uint32_t i = 0; i < writes.size(); ++i) {
        auto& w = writes[i];
        if (w.source >= count || (w.destination != noParent && w.destination >= count)) return false;
        w.ordinal = i;
        inverse[i].row = w.source;
    }
    const auto earlier = [](const RowPlacement& a, const RowPlacement& b) { return a.row < b.row; };
    if (!std::is_sorted(inverse.begin(), inverse.end(), earlier))
        std::sort(inverse.begin(), inverse.end(), earlier);
    // Contiguous runs share one following neighbor. Interleaved children
    // need their own anchors even when their parent was the only drag root.
    uint32_t next = count, anchor = noParent;
    for (size_t i = inverse.size(); i-- > 0;) {
        auto& p = inverse[i];
        if (p.row == next) return false;
        if (p.row + 1 != next) anchor = p.row + 1;
        p.neighbor = anchor;
        next = p.row;
    }
    // Resolve stable ties by record order. For each anchor subtract the
    // rows already removed before it and add those already placed.
    const auto before = [](const RowWrite& a, const RowWrite& b) {
        return a.destination == b.destination ? a.ordinal < b.ordinal : a.destination < b.destination;
    };
    if (!std::is_sorted(writes.begin(), writes.end(), before))
        std::sort(writes.begin(), writes.end(), before);
    uint32_t removed = 0, placed = 0;
    for (auto& w : writes) {
        const uint32_t at = w.destination == noParent ? count : w.destination;
        while (removed < inverse.size() && inverse[removed].row < at) ++removed;
        if (removed < inverse.size() && inverse[removed].row == at) return false;
        w.destination = at - removed + placed++;
    }
    return true;
}

bool selectionFocus(SelectionView saved, u32& ordinal) {
    ordinal = kInvalidU32;
    if (saved.ordered.empty()) return !saved.primary.isValid();
    if (!saved.primary.isValid() || saved.ordered.size() >= kInvalidU32) return false;
    for (u32 i = 0; i < saved.ordered.size(); ++i) {
        const auto id = saved.ordered[i];
        if (!id.isValid()) return false;
        if (id != saved.primary) continue;
        if (ordinal != kInvalidU32) return false;
        ordinal = i;
    }
    return ordinal != kInvalidU32;
}

bool projectVisibility(std::span<VisibilityRow> rows) {
    using V = VisibilityRow;
    for (auto& row : rows) row.flags = V::local(row.flags);
    for (u32 i = 0; i < rows.size(); ++i) {
        if (rows[i].flags & V::Done) continue;
        u32 id = i, head = kInvalidU32;
        while (id != kInvalidU32) {
            if (id >= rows.size()) return false;
            auto& r = rows[id];
            if (r.flags & V::Done) break;
            if (r.flags & V::Visiting) return false;
            r.flags |= V::Visiting;
            r.link = head;
            head = id;
            id = r.parent;
        }
        u32 parent = id == kInvalidU32 ? V::Enabled | V::Pass : rows[id].flags;
        while (head != kInvalidU32) {
            auto& r = rows[head];
            parent = r.flags = V::inherit(r.flags, parent) | V::Done;
            head = r.link;
        }
    }
    return true;
}

u32 projectBrowser(std::span<BrowserNode> nodes, std::span<BrowserRow> rows) {
    using N = BrowserNode;
    const auto n = nodes.size();
    if (rows.size() != n || n >= kInvalidU32) return kInvalidU32;
    for (u32 i = 0; i < n; ++i) {
        auto& node = nodes[i];
        if (node.parent != kInvalidU32 && node.parent >= n) return kInvalidU32;
        node.first = node.next = kInvalidU32;
        node.flags &= N::Folded | N::Hidden | N::Reveal;
        rows[i] = {i, 0, false, false};
    }
    auto before = [&](const BrowserRow& a, const BrowserRow& b) {
        const auto i = a.denseSlot, j = b.denseSlot;
        return nodes[i].order == nodes[j].order ? i < j : nodes[i].order < nodes[j].order;
    };
    if (!std::is_sorted(rows.begin(), rows.end(), before)) std::sort(rows.begin(), rows.end(), before);
    u32 head = kInvalidU32;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        const u32 slot = it->denseSlot;
        auto& node = nodes[slot];
        if (node.flags & N::Hidden) continue;
        auto& first = node.parent == kInvalidU32 ? head : nodes[node.parent].first;
        node.next = first;
        first = slot;
        if (node.flags & N::Reveal) {
            for (u32 p = node.parent; p != kInvalidU32 && !(nodes[p].flags & N::Visited); p = nodes[p].parent) {
                auto& flags = nodes[p].flags;
                if (flags & N::Folded) flags = (flags & ~N::Folded) | N::Opened;
                flags |= N::Visited;
            }
        }
    }
    u32 count = 0, depth = 0;
    for (u32 slot = head; slot != kInvalidU32;) {
        const auto& node = nodes[slot];
        const bool children = node.first != kInvalidU32;
        const bool open = !children || !(node.flags & N::Folded);
        rows[count++] = {slot, depth, children, open};
        if (children && open) {
            ++depth;
            slot = node.first;
            continue;
        }
        while (nodes[slot].next == kInvalidU32 && depth) {
            slot = nodes[slot].parent;
            --depth;
        }
        slot = nodes[slot].next;
    }
    return count;
}

u32 projectStock(std::span<BrowserNode> nodes, std::span<StockRow> stock, std::span<BrowserRow> sheets,
                 std::span<const u32> roots, bool discover) {
    using S = StockRow;
    const u32 end = kInvalidU32;
    const size_t n = nodes.size();
    if (stock.size() != n || sheets.size() != n || n >= end) return end;
    for (u32 i = 0; i < n; ++i) {
        nodes[i].flags = 0;
        auto& s = stock[i];
        const u32 kind = s.flags & (S::Group | S::Profile | S::Generator | S::Instance);
        if ((kind & (kind - 1)) || (s.source != end && s.source >= n)) return end;
        s = {s.flags & (S::Group | S::Profile | S::Generator | S::Instance | S::Disabled), s.source};
    }
    if (projectBrowser(nodes, sheets) != n) return end; // Reject cyclic or invalid parents.
    for (const auto& row : sheets) {
        const u32 i = row.denseSlot, p = nodes[i].parent;
        if (p != end) stock[i].flags |= stock[p].flags & S::Disabled;
    }
    // Preserve the direct chain for pivot cancellation. Resolve the geometry
    // and the nearest physical blank independently in one bottom-up walk.
    for (u32 i = 0; i < n; ++i) if (stock[i].flags & S::Profile) {
        stock[i].profile = stock[i].blank = i;
        if (nodes[i].parent != end && (stock[nodes[i].parent].flags & S::Profile))
            stock[i].flags |= S::Placed;
    }
    auto unresolved = [&](u32 i) { return i != end && (stock[i].flags & S::Instance) && !(stock[i].flags & S::Resolved); };
    for (u32 i = 0; i < n; ++i) if (unresolved(i)) {
        u32 head = end;
        for (u32 j = i; unresolved(j); j = stock[j].source) {
            auto& row = stock[j];
            if (row.flags & S::Walking) return end;
            row.flags |= S::Walking;
            row.nextUse = head;
            head = j;
        }
        while (head != end) {
            const u32 j = head, p = nodes[j].parent;
            auto& row = stock[j];
            head = std::exchange(row.nextUse, end);
            row.flags = (row.flags & ~S::Walking) | S::Resolved;
            if (row.source == end) continue;
            row.profile = stock[row.source].profile;
            row.blank = stock[row.source].blank;
            if (row.profile != end && p != end && (stock[p].flags & S::Profile)) {
                row.flags |= S::Placed;
                row.blank = j;
            }
        }
    }
    auto link = [&](u32 profile, u32 use, u32 consumer) {
        if (profile == end) return;
        auto& s = stock[use];
        s.consumer = consumer;
        s.nextUse = stock[profile].firstUse;
        stock[profile].firstUse = use;
    };
    for (size_t k = n; k--;) {
        const auto i = static_cast<u32>(k);
        const auto flags = stock[i].flags;
        if (flags & S::Disabled) continue;
        if (flags & S::Instance) {
            const auto p = nodes[i].parent;
            if (!(flags & S::Placed))
                link(stock[i].blank, i, p != end && (stock[p].flags & S::Generator) ? p : i);
        } else if (flags & S::Generator) {
            for (u32 c = nodes[i].first; c != end; c = nodes[c].next)
                if ((stock[c].flags & (S::Profile | S::Disabled)) == S::Profile) link(c, c, i);
        }
    }
    // Collapse repeated references under one generator without scanning older consumers.
    u32 count = 0;
    for (u32 i = 0; i < n; ++i) if (stock[i].blank == i) {
        for (auto* p = &stock[i].firstUse; *p != end;) {
            auto& use = stock[*p];
            auto& last = stock[use.consumer].lastProfile;
            if (last == i) *p = use.nextUse;
            else { last = i; p = &use.nextUse; }
        }
        if (discover && (stock[i].flags & S::Profile)) for (u32 c = nodes[i].first; c != end; c = nodes[c].next)
            if (stock[c].flags & S::Placed) { sheets[count++].denseSlot = i; break; }
    }
    if (!discover) for (u32 root : roots) {
        if (root >= n) return end;
        for (u32 i = root;;) {
            auto& flags = stock[i].flags;
            if (!(flags & S::Listed)) {
                flags |= S::Listed;
                if (flags & S::Profile) sheets[count++].denseSlot = i;
                else if ((flags & S::Group) && nodes[i].first != end) { i = nodes[i].first; continue; }
            }
            while (i != root && nodes[i].next == end) i = nodes[i].parent;
            if (i == root) break;
            i = nodes[i].next;
        }
    }
    return count;
}

double revealRow(double scroll, double extent, double top, double height) {
    top = std::max(0.0, top);
    return std::clamp(scroll, std::max(0.0, top - std::max(0.0, extent - height)), top);
}

BrowserClick browserClick(u32 count, u32 row, u32 anchor, bool shift, bool ctrl, bool selected) {
    BrowserClick out{0, 0, shift || ctrl, ctrl, ctrl ? !selected : !shift};
    if (!ctrl && shift && row < count && anchor < count) {
        out.first = std::min(anchor, row);
        out.after = std::max(anchor, row) + 1u;
    }
    return out;
}

BrowserNavigation navigateBrowser(BrowserKey key, u32 row, u32 count, bool hasChildren, bool folded) {
    using N = BrowserNavigation;
    if (!count) return {};
    switch (key) {
        case BrowserKey::Home: return {N::Select, 0};
        case BrowserKey::End: return {N::Select, count - 1};
        case BrowserKey::Up: return {N::Select, row && row < count ? row - 1 : 0};
        case BrowserKey::Down: return {N::Select, row < count ? std::min(row + 1, count - 1) : 0};
        case BrowserKey::Left:
            if (row < count) return {hasChildren && !folded ? N::Fold : N::Parent, row};
            break;
        case BrowserKey::Right:
            if (row < count && hasChildren) {
                if (folded) return {N::Fold, row};
                if (row + 1 < count) return {N::Child, row + 1};
            }
            break;
    }
    return {};
}

BrowserScroll browserScroll(u32 exit, double prevX, double prevY, double x, double y,
                            double width, double height, double elapsed, double position, double maximum) {
    constexpr u32 inside = 0, side = 1, vertical = 2;
    const bool beyondX = x < 0 || x > width, beyondY = y < 0 || y > height;
    if (!beyondX && !beyondY) exit = inside;
    else if (exit == inside) {
        if (!beyondX) exit = vertical;
        else if (!beyondY) exit = side;
        else {
            const auto dx = std::abs(x - prevX), dy = std::abs(y - prevY);
            const auto toX = std::abs((x < 0 ? 0. : width) - prevX);
            const auto toY = std::abs((y < 0 ? 0. : height) - prevY);
            exit = toX * dy <= toY * dx ? side : vertical;
        }
    }
    const auto edge = std::min(24., height / 2);
    const auto distance = y < edge ? y - edge : y > height - edge ? y - height + edge : 0.;
    const auto speed = exit == side ? 0. : 12. * distance;
    maximum = std::max(0., maximum);
    const auto next = std::clamp(position + speed * std::max(0., elapsed), 0., maximum);
    return {next, exit, u32(speed < 0 ? next > 0 : speed > 0 && next < maximum)};
}

i32 browserDropZone(double offset, double height, bool hasChildren) {
    if (offset * 17 < height * 4) return -1;
    return hasChildren || offset * 17 < height * 12 ? 0 : 1;
}

BrowserMarquee BrowserMarquee::clip(double x, double y, double px, double py,
                                    double width, double height, bool allowTags) {
    return {std::max(0., std::min(x, px)), std::max(0., std::min(y, py)),
            std::min(width, std::max(x, px)), std::min(height, std::max(y, py)),
            allowTags && px > x && x >= width * .5};
}

bool BrowserMarquee::hits(double x0, double y0, double x1, double y1) const {
    return left <= right && top <= bottom && x1 >= left && x0 <= right && y1 >= top && y0 <= bottom;
}

comp_sel::SetOp BrowserMarquee::operation(bool shift, bool ctrl) const {
    using comp_sel::SetOp;
    if (ctrl && !tags) return SetOp::Toggle;
    return shift || ctrl ? SetOp::Add : SetOp::Replace;
}

BrowserMarquee::Span BrowserMarquee::tagRange(double clipRight, double width, double pan, u32 count) const {
    const double clipLeft = clipRight - width;
    if (!count || width <= 0 || right < clipLeft || left > clipRight) return {};
    // Contact with the marquee is inclusive. At the column clip itself
    // an entirely hidden 16 px chip must not count as a hit.
    const double x = clipLeft + pan + 1;
    const double first = std::max(std::ceil((left - x - 16) / 17), std::floor((clipLeft - x - 16) / 17) + 1);
    const double after = std::min(std::floor((right - x) / 17) + 1, std::ceil((clipRight - x) / 17));
    if (!(first < after && after > 0 && first < count)) return {};
    return {u32(std::max(0., first)), u32(std::min(double(count), after))};
}

SelectionPlan orderSelection(std::span<SelectionRow> rows, bool toggle) {
    if (rows.empty()) return {};
    const auto focus = rows.front().slot;
    const bool remove = toggle && std::any_of(rows.begin() + 1, rows.end(),
        [focus](const auto& row) { return row.slot == focus; });
    if (remove) {
        const auto end = std::remove_if(rows.begin(), rows.end(),
            [focus](const auto& row) { return row.slot == focus; });
        rows = rows.first(static_cast<size_t>(end - rows.begin()));
        if (rows.empty()) return {};
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.order != b.order ? a.order < b.order : a.slot < b.slot;
    });
    const auto end = std::unique(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.slot == b.slot;
    });
    return {static_cast<uint32_t>(end - rows.begin()), remove ? rows.front().slot : focus};
}

Mat4d unpackLocal(const PackedFrame& value) {
    return Mat4d::unpackAffine(value.data());
}

bool packLocal(const Mat4d& m, PackedFrame& value) {
    value = m.packedAffine();
    return std::all_of(value.begin(), value.end(), [](double x) { return std::isfinite(x); });
}

bool placeHierarchy(std::span<const HierarchyRow> rows, std::span<const HierarchyWrite> writes,
                    std::span<HierarchyPose> poses) {
    using Basis = HierarchyBasis;
    const auto n = rows.size();
    if (!n || n >= newGroup || poses.size() != n + 1 || writes.empty() || writes.size() > n + 1) return false;
    for (uint32_t i = 0; i < n; ++i) {
        if (rows[i].parent != noParent && rows[i].parent >= n) return false;
        if (poses[i].basis > Basis::WorldCloner) return false;
        poses[i].marked = 0;
        for (double v : poses[i].local) if (!std::isfinite(v)) return false;
    }
    const auto resolved = [&](uint32_t i) { return poses[i].basis >= Basis::World; };
    const auto inherited = [&](uint32_t p) {
        return p != noParent && (poses[p].basis == Basis::Cloner || poses[p].basis == Basis::WorldCloner)
            ? noParent : p;
    };
    const auto parent = [&](uint32_t i) {
        return resolved(i) ? noParent : inherited(rows[i].parent);
    };
    const auto matrix = [&](uint32_t i) { return unpackLocal(poses[i].local); };

    // The first common ancestor cancels, even when its translation would
    // round away the entire edit. Cache the destination inverse for siblings.
    if (writes.front().node == newGroup) {
        const auto anchor = writes.front().anchor, p = writes.front().parent;
        if ((p != noParent && p >= n) || writes.size() < 2) return false;
        const bool adopt = anchor == noParent;
        if (adopt) {
            if (poses.back().basis > Basis::Cloner) return false;
            if (!packLocal(Mat4d::identity(), poses.back().local)) return false;
        } else {
            if (anchor >= n || writes[1].node != anchor || rows[anchor].parent != p) return false;
            if (!resolved(anchor)) poses.back().local = poses[anchor].local;
        }
        for (double v : poses.back().local) if (!std::isfinite(v)) return false;
        const auto group = unpackLocal(poses.back().local);
        const auto destination = adopt && poses.back().basis == Basis::Cloner ? noParent : inherited(p);
        for (auto i = destination; i != noParent; i = parent(i)) {
            if (poses[i].marked) return false;
            poses[i].marked = 1;
        }
        uint32_t previous = newGroup;
        Mat4d inverse{};
        for (const auto& w : writes.subspan(1)) {
            if (w.node >= n || w.parent != newGroup || w.anchor != noParent || poses[w.node].marked) return false;
            if (adopt && rows[w.node].parent == (poses.back().basis == Basis::Cloner ? noParent : p)) {
                // The pending identity frame leaves the authored coordinates unchanged.
                poses[w.node].marked = HierarchyPose::unchanged;
                continue;
            }
            auto source = matrix(w.node);
            auto common = parent(w.node);
            size_t depth = 0;
            poses[w.node].marked = 2;
            while (common != noParent && poses[common].marked != 1) {
                if (poses[common].marked > 1) return false;
                if (++depth >= n) return false;
                source = Mat4d::mulAffine(matrix(common), source);
                common = parent(common);
            }
            if (common != previous) {
                auto target = group;
                for (auto i = destination; i != common; i = parent(i))
                    target = Mat4d::mulAffine(matrix(i), target);
                if (!Mat4d::tryInverseAffine(target, inverse)) return false;
                for (double v : inverse.m) if (!std::isfinite(v)) return false;
                previous = common;
            }
            const auto local = w.node == anchor && !resolved(anchor)
                ? Mat4d::identity() : Mat4d::mulAffine(inverse, source);
            if (!packLocal(local, poses[w.node].local)) return false;
        }
        return true;
    }

    // Ordinary promotion is exactly one product. A resolved world input
    // needs the new parent's inverse, which is common to this child run.
    uint32_t removed = noParent;
    Mat4d inverse{};
    bool ready = false;
    for (const auto& w : writes) {
        if (w.node >= n || poses[w.node].marked) return false;
        poses[w.node].marked = 1;
        if (w.removes()) {
            if (rows[w.node].role != HierarchyRole::Group || w.parent != noParent) return false;
            removed = w.node;
            ready = false;
            continue;
        }
        if (removed == noParent || w.anchor != removed || rows[w.node].parent != removed ||
            w.parent != rows[removed].parent) return false;
        const bool absolute = resolved(w.node);
        auto local = matrix(w.node);
        if (!absolute) local = Mat4d::mulAffine(matrix(removed), local);
        if (absolute || resolved(removed)) {
            if (!ready) {
                Mat4d target{};
                size_t depth = 0;
                for (auto i = inherited(w.parent); i != noParent; i = parent(i)) {
                    if (++depth > n) return false;
                    target = Mat4d::mulAffine(matrix(i), target);
                }
                if (!Mat4d::tryInverseAffine(target, inverse)) return false;
                for (double v : inverse.m) if (!std::isfinite(v)) return false;
                ready = true;
            }
            local = Mat4d::mulAffine(inverse, local);
        }
        if (!packLocal(local, poses[w.node].local)) return false;
    }
    return true;
}

ParentResult changeParent(std::span<const ParentFrame> source, std::span<const ParentFrame> destination,
                          ParentChange& change) {
    if (source.empty() || source.front().slot == noParent) return ParentResult::Invalid;
    const uint32_t owner = source.front().slot;
    auto validate = [owner](std::span<const ParentFrame> path, bool fromOwner) {
        for (size_t i = 0; i < path.size(); ++i) {
            const auto& row = path[i];
            if (row.slot == noParent || row.absolute > 1 || (row.slot == owner && (!fromOwner || i)))
                return false;
            for (double v : row.local) if (!std::isfinite(v)) return false;
        }
        return true;
    };
    if (!validate(source, true) || !validate(destination, false)) return ParentResult::Invalid;
    const auto before = source.size() > 1 ? source[1].slot : noParent;
    const auto after = destination.empty() ? noParent : destination.front().slot;
    if (before == after) return ParentResult::Unchanged;

    // Remove the common suffix before multiplying. Subtracting two world
    // translations can discard an entire local edit far from the origin.
    auto effective = [](std::span<const ParentFrame> path) {
        for (size_t i = 0; i < path.size(); ++i) if (path[i].absolute) return path.first(i + 1);
        return path;
    };
    source = effective(source);
    destination = effective(destination);
    while (!destination.empty() && source.size() > 1 && source.back().slot == destination.back().slot) {
        source = source.first(source.size() - 1);
        destination = destination.first(destination.size() - 1);
    }
    auto compose = [](std::span<const ParentFrame> path) {
        Mat4d result{};
        for (const auto& row : path) result = Mat4d::mulAffine(unpackLocal(row.local), result);
        return result;
    };
    auto local = compose(source);
    if (!destination.empty()) {
        const auto parent = compose(destination);
        Mat4d inverse{};
        if (!Mat4d::tryInverseAffine(parent, inverse)) return ParentResult::Invalid;
        local = Mat4d::mulAffine(inverse, local);
    }
    PackedFrame packed{};
    if (!packLocal(local, packed)) return ParentResult::Invalid;
    change = {before, after, packed};
    return ParentResult::Changed;
}

} // namespace frame::editor
