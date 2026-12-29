#include "editor/parent_edit.hpp"
#include "core/pure_math.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

u8 CameraTransfer::admit(u8 flags, u8 enabledBit) {
    if (occupied) return static_cast<u8>(flags & ~enabledBit);
    occupied = (flags & enabledBit) != 0;
    return flags;
}

std::string_view channelReference(std::string_view path) {
    if (path.starts_with("tag:") || path.starts_with("mat:")) path.remove_prefix(4);
    else if (path.starts_with("pose:")) path.remove_prefix(5);
    else return {};
    return path.substr(0, path.find(':'));
}

bool freezeTargetLocal(TargetFreeze& row) {
    const auto valid = [](const auto& a) {
        return std::all_of(a.begin(), a.end(), [](double v) { return std::isfinite(v); });
    };
    if (!valid(row.local) || !valid(row.parent) || !valid(row.world) || !valid(row.pivot)) return false;
    Mat4d parent = unpackLocal(row.parent);
    Mat4d world = unpackLocal(row.world);
    const Mat4d local = unpackLocal(row.local);
    // Only the basis changes. Ignore origin terms before inversion to
    // avoid subtracting two large, already rounded world coordinates.
    for (unsigned i = 12; i < 15; ++i) parent.m[i] = world.m[i] = 0.;
    Mat4d inverse{};
    if (!Mat4d::tryInverseAffine(parent, inverse)) return false;
    auto frozen = Mat4d::mulAffine(inverse, world);
    preservePivotTranslation(frozen, local, {row.pivot[0], row.pivot[1], row.pivot[2]});
    PackedFrame result{};
    if (!packLocal(frozen, result)) return false;
    row.local = result;
    return true;
}

static bool solveTargetGraph(std::span<TargetRow> rows, u32* order) {
    using Row = TargetRow;
    if (rows.size() >= Row::unbound) return false;
    const auto size = static_cast<u32>(rows.size());
    // Validate all kinds before overwriting object indices with list links.
    for (auto& row : rows) {
        if (row.parent != Row::none && row.parent >= size) return false;
        if (row.object < Row::unbound &&
            (row.object >= size || rows[row.object].object != Row::none)) return false;
        row.first = Row::none;
        row.incoming = 0;
    }
    for (u32 i = 0; i < size; ++i) {
        auto& row = rows[i];
        if (row.parent != Row::none) ++rows[row.parent].incoming;
        if (row.object < size) {
            auto& head = rows[row.object].first;
            row.object = head;
            head = i;
            ++row.incoming;
        }
    }
    // Drop each source exactly once. A zero count can hold the next ready
    // row, so even a deep chain needs neither recursion nor a second array.
    u32 ready = Row::none;
    auto push = [&](u32 i) {
        rows[i].incoming = ready;
        ready = i;
    };
    for (u32 i = 0; i < size; ++i) if (!rows[i].incoming) push(i);
    u32 visited = 0, head = Row::none;
    while (ready != Row::none) {
        const u32 source = ready;
        auto& row = rows[source];
        ready = row.incoming;
        // Edges point at dependencies. Reverse the completed rows to put
        // every inherited frame and locator before the owner that uses it.
        if (order) {
            row.incoming = head;
            head = source;
        }
        ++visited;
        if (row.parent != Row::none && !--rows[row.parent].incoming) push(row.parent);
        for (u32 i = row.first; i != Row::none; i = rows[i].object) {
            if (!--rows[i].incoming) push(i);
        }
    }
    if (visited != size) return false;
    if (order) *order = head;
    return true;
}

bool validReplicaLinks(std::span<ReplicaRow> rows) {
    using R = ReplicaRow;
    constexpr u32 none = R::none, adopted = 8;
    const auto n = rows.size();
    if (n >= none) return false;
    for (auto& r : rows) {
        if ((r.parent != none && r.parent >= n) || (r.source != none && r.source >= n) ||
            (r.flags & ~(R::Moved | R::Bound | R::Independent))) return false;
        r.first = r.next = none;
        r.work = r.parent != none;
    }
    for (u32 i = 0; i < n; ++i) {
        auto& r = rows[i];
        if (r.parent != none) {
            auto& head = rows[r.parent].first;
            r.next = head;
            head = i;
        }
        if (r.source != none) ++rows[r.source].work;
    }

    // A count that falls to zero becomes a queue link, then a reverse
    // topological link. All released parent and source edges are already gone.
    u32 ready = none, done = none, count = 0;
    auto push = [&](u32 i) { rows[i].work = ready; ready = i; };
    for (u32 i = 0; i < n; ++i) if (!rows[i].work) push(i);
    while (ready != none) {
        const u32 i = ready;
        auto& r = rows[i];
        ready = r.work;
        r.work = done;
        done = i;
        ++count;
        for (auto c = r.first; c != none; c = rows[c].next) if (!--rows[c].work) push(c);
        if (r.source != none && !--rows[r.source].work) push(r.source);
    }
    if (count != n) return false;
    while (done != none) {
        auto& r = rows[done];
        if (r.parent != none && (r.flags & (R::Moved | adopted))) rows[r.parent].flags |= adopted;
        done = r.work;
        r.work = 0;
    }

    // An edge into an owner's subtree need not form a graph cycle. Test
    // newly adopted branches and fresh bindings only, so old dormant links
    // can be repaired. Follow aliases and generators in the proposed graph.
    // The retired counts now hold a queue shared by both walks. Any
    // intersection is a conflict, so at most n distinct indices are stored.
    constexpr u32 below = 16, path = 32, seen = 64;
    for (const auto& owner : rows) {
        if (owner.source == none || owner.first == none) continue;
        const bool bind = owner.flags & R::Bound;
        if (!bind && (!(owner.flags & R::Independent) || !(owner.flags & adopted))) continue;
        u32 used = 0;
        auto children = [&](const R& row) {
            for (auto c = row.first; c != none; c = rows[c].next) {
                auto& child = rows[c];
                if (bind || (row.flags & below) || (child.flags & R::Moved)) child.flags |= below;
                else if (!(child.flags & adopted)) continue;
                child.flags |= path;
                rows[used++].work = c;
            }
        };
        children(owner);
        for (u32 j = 0; j < used; ++j) children(rows[rows[j].work]);
        const u32 end = used;
        if (!end) continue;
        auto follow = [&](u32 i) {
            if (i != none && !(rows[i].flags & seen)) {
                if (rows[i].flags & path) return false;
                rows[i].flags |= seen;
                rows[used++].work = i;
            }
            return true;
        };
        if (!follow(owner.source)) return false;
        for (u32 j = end; j < used; ++j) {
            const auto& r = rows[rows[j].work];
            if (!follow(r.source)) return false;
            for (auto c = r.first; c != none; c = rows[c].next) if (!follow(c)) return false;
        }
        for (u32 j = 0; j < used; ++j) rows[rows[j].work].flags &= ~(below | path | seen);
    }
    return true;
}

bool validTargetLinks(std::span<TargetRow> rows) {
    return solveTargetGraph(rows, nullptr);
}

u32 targetOrder(std::span<TargetRow> rows, u32 camera) {
    using Row = TargetRow;
    if (camera != Row::none && (camera >= rows.size() || rows[camera].object != Row::none)) return Row::none;
    return targetOrder(rows, {&camera, camera != Row::none ? 1u : 0u});
}

u32 targetOrder(std::span<TargetRow> rows, std::span<const u32> owners) {
    using Row = TargetRow;
    u32 head = Row::none;
    if (!solveTargetGraph(rows, &head)) return Row::none;
    if (owners.empty()) return head;

    // The binding lists are dead after ordering. Use their words as an
    // intrusive stack. Mark each driver once, including shared ancestors.
    for (auto& row : rows) row.object = Row::none;
    u32 stack = Row::unbound;
    auto push = [&](u32 i) {
        if (i == Row::none || rows[i].object != Row::none) return;
        rows[i].object = stack;
        stack = i;
    };
    for (auto i : owners) {
        if (i >= rows.size() || rows[i].object != Row::none) return Row::none;
        push(i);
    }
    while (stack != Row::unbound) {
        auto& driver = rows[stack];
        stack = driver.object;
        driver.object = 0;
        push(driver.parent);
        push(driver.first);
    }
    return head;
}

const Guid128* instanceTarget(const InstanceBinding& edit, Guid128 current, bool inverse) {
    const auto& from = inverse ? edit.after : edit.before;
    const auto& to = inverse ? edit.before : edit.after;
    if (!edit.owner.isValid() || current != from || to == from || from == edit.owner || to == edit.owner)
        return nullptr;
    return &to;
}

const ParentState* parentTarget(const ParentEdit& edit, Guid128 current, bool inverse) {
    const auto& source = inverse ? edit.after : edit.before;
    const auto& target = inverse ? edit.before : edit.after;
    if (!edit.owner.isValid() || source.parent != current || current == edit.owner ||
        target.parent == edit.owner || current == target.parent ||
        !source.local.finite() || !target.local.finite()) return nullptr;
    return &target;
}

bool writeParent(ParentState& live, const ParentEdit& edit, bool inverse) {
    const auto* target = parentTarget(edit, live.parent, inverse);
    if (!target) return false;
    live = *target;
    return true;
}

bool writeOwnerLink(std::optional<Guid128>& live, const OwnerLink& row, bool parentPresent, bool insert) {
    if (!row.owner.isValid() || row.owner == row.parent || (row.parent.isValid() && !parentPresent)) return false;
    if (insert) {
        if (live) return false;
        live = row.parent;
    } else {
        if (!live || *live != row.parent) return false;
        live.reset();
    }
    return true;
}

bool writeOwnerPayload(OwnerPayload& target, const OwnerPayload& source, OwnerTransfer transfer) {
    const bool create = transfer == OwnerTransfer::Create;
    if (!create && transfer != OwnerTransfer::Capture && transfer != OwnerTransfer::Restore) return false;
    // New Targets use their parent's frame. Only wrapping can supply a
    // placement at creation. Hosts still capture Target references.
    if (source.isTarget && (!create || source.hasLocal)) return false;
    if ((!create && !source.name.data()) || (source.hasLocal && !source.local.finite()) ||
        (source.hasPivot && (create || !source.pivot.finite()))) return false;
    // An empty authored name is distinct from an omitted one. Preserve
    // native metre components and the presence of an explicit identity.
    OwnerPayload next{};
    next.isTarget = source.isTarget;
    next.name = source.name.data() ? source.name :
        (source.isTarget ? std::string_view{defaultTargetName} : std::string_view{defaultGroupName});
    if (source.hasLocal) { next.local = source.local; next.hasLocal = true; }
    if (!create) {
        if (source.hasPivot) { next.pivot = source.pivot; next.hasPivot = true; }
        next.visible = source.visible;
        next.enabled = source.enabled;
    }
    target = next;
    return true;
}

} // namespace frame::editor
