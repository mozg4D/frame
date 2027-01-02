#pragma once

#include "editor/view_state.hpp"
#include "geometry/spatial_index.hpp"

#include <compare>
#include <functional>

namespace frame::editor::view {

struct SpatialBox {
    Vec3d lo, hi;
    bool finite() const noexcept {
        return std::isfinite(lo.x) && std::isfinite(lo.y) && std::isfinite(lo.z) &&
               std::isfinite(hi.x) && std::isfinite(hi.y) && std::isfinite(hi.z);
    }
    template<class Less = std::less<>>
    void include(const SpatialBox& b, Less less = {}) noexcept {
        lo = {std::min(lo.x,b.lo.x,less), std::min(lo.y,b.lo.y,less), std::min(lo.z,b.lo.z,less)};
        hi = {std::max(hi.x,b.hi.x,less), std::max(hi.y,b.hi.y,less), std::max(hi.z,b.hi.z,less)};
    }
    void expandInvalid() noexcept {
        if (!finite()) {
            constexpr f64 inf = std::numeric_limits<f64>::infinity();
            lo = {-inf,-inf,-inf};
            hi = {inf,inf,inf};
        }
    }
};

// Bound evaluated positions, independently of handle extents or Float32 line copies.
// Total order keeps signed zero and nonfinite extrema independent of traversal.
struct SplineSampleBounds {
    static constexpr f64 inf = std::numeric_limits<f64>::infinity();
    static constexpr SpatialBox empty{{inf,inf,inf},{-inf,-inf,-inf}};
    static constexpr auto less = [](f64 x, f64 y) { return std::strong_order(x,y) < 0; };
    SpatialBox display = empty, row = empty;

    void include(Vec3d p) noexcept { row.include({p,p},less); }

    SpatialBox finishSegment() noexcept {
        auto result = row;
        row = empty;
        if (result.lo.x > result.hi.x) return result;
        if (!result.finite()) {
            constexpr f64 nan = std::numeric_limits<f64>::quiet_NaN();
            result = display = {{nan,nan,nan},{nan,nan,nan}};
        } else if (!std::isnan(display.lo.x)) display.include(result,less);
        return result;
    }
};

struct PickRay {
    Vec3d origin, direction, centerMm;
    f64 scale, nearP, farP;
    bool intersects(const SpatialBox& box) const noexcept {
        const auto lo = (box.lo - centerMm) * scale;
        const auto hi = (box.hi - centerMm) * scale;
        f64 t0 = nearP, t1 = farP;
        for (auto axis : {spatial::X,spatial::Y,spatial::Z}) {
            const auto a = spatial::component(lo,axis), b = spatial::component(hi,axis);
            const auto o = spatial::component(origin,axis), d = spatial::component(direction,axis);
            // Match the roundoff of the normalized GPU position and affine.
            const auto pad = 1e-5 + std::max({1.0,std::abs(a),std::abs(b)}) * 0x1p-22;
            if (std::abs(d) < 1e-20) {
                if (o < a - pad || o > b + pad) return false;
            } else {
                const auto u = (a - pad - o) / d, v = (b + pad - o) / d;
                t0 = std::max(t0,std::min(u,v));
                t1 = std::min(t1,std::max(u,v));
                if (t0 > t1) return false;
            }
        }
        return true;
    }
};

struct ScreenBox {
    Vec2d lo{}, hi{};
    enum State : u32 { Uncertain, Visible, Behind } state = Uncertain;
};

struct SplineProjection {
    Mat4d frame;
    f64 cx, cy, pixels, ortho;
    Vec2d cursor;
    f64 radius, frontOnly;

    static constexpr f64 eps = std::numeric_limits<f64>::epsilon();
    static constexpr f64 tiny = std::numeric_limits<f64>::denorm_min();
    static f64 up(f64 v) noexcept { return v + std::max(tiny, std::abs(v) * eps); }
    static f64 down(f64 v) noexcept { return -up(-v); }

    ScreenBox project(const SpatialBox& b) const noexcept {
        if (!b.finite() || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(pixels)) return {};
        const auto& m = frame.m;
        for (f64 x : m) if (!std::isfinite(x)) return {};
        const Vec3d a{std::max(std::abs(b.lo.x),std::abs(b.hi.x)), std::max(std::abs(b.lo.y),std::abs(b.hi.y)),
                      std::max(std::abs(b.lo.z),std::abs(b.hi.z))};
        // Enclose affine dot products even with cancellation and subnormal operands.
        const auto error = [&](int r, f64 extra = 0) {
            const auto p = up(up(std::abs(m[r])*a.x) + up(std::abs(m[r+4])*a.y));
            const auto q = up(up(p + up(std::abs(m[r+8])*a.z)) + up(std::abs(m[r+12]) + extra));
            return up(up(q * 32 * eps) + 8 * tiny);
        };
        const f64 ex = error(0), ey = error(1), ez = error(2, 3.2);
        if (!std::isfinite(ex) || !std::isfinite(ey) || !std::isfinite(ez)) return {};
        const auto extreme = [&](int r, bool maximum) {
            const auto x = m[r], y = m[r+4], z = m[r+8];
            return x*((x >= 0) == maximum ? b.hi.x : b.lo.x) + y*((y >= 0) == maximum ? b.hi.y : b.lo.y) +
                   z*((z >= 0) == maximum ? b.hi.z : b.lo.z) + m[r+12];
        };
        auto low = pixels, high = pixels;
        if (!ortho) {
            const f64 nearP = down(3.2 - extreme(2,true) - 2*ez), farP = up(3.2 - extreme(2,false) + 2*ez);
            if (std::isfinite(farP) && farP <= 0) return {{},{},ScreenBox::Behind};
            if (!(nearP > 0) || !std::isfinite(farP)) return {};
            low = down(pixels / (pixels >= 0 ? farP : nearP));
            high = up(pixels / (pixels >= 0 ? nearP : farP));
        }
        const auto interval = [&](int r, f64 e) {
            const f64 mn = down(extreme(r,false) - 2*e), mx = up(extreme(r,true) + 2*e);
            const auto [left,right] = std::minmax({mn*low,mn*high,mx*low,mx*high});
            return Vec2d{down(left),up(right)};
        };
        const auto x = interval(0,ex), y = interval(1,ey);
        const Vec2d lo{down(cx + x.x),down(cy - y.y)}, hi{up(cx + x.y),up(cy - y.x)};
        if (!std::isfinite(lo.x) || !std::isfinite(lo.y) || !std::isfinite(hi.x) || !std::isfinite(hi.y)) return {};
        return {lo,hi,ScreenBox::Visible};
    }
    bool hit(const ScreenBox& b) const noexcept {
        if (!std::isfinite(cursor.x) || !std::isfinite(cursor.y)) return true;
        if (b.state != ScreenBox::Visible) return !frontOnly || b.state != ScreenBox::Behind;
        const auto pad = radius + 32 * eps * std::max({1.0,std::abs(cursor.x),std::abs(cursor.y),
            std::abs(b.lo.x),std::abs(b.lo.y),std::abs(b.hi.x),std::abs(b.hi.y)});
        return cursor.x >= down(b.lo.x-pad) && cursor.x <= up(b.hi.x+pad) &&
               cursor.y >= down(b.lo.y-pad) && cursor.y <= up(b.hi.y+pad);
    }
};

// Refit marks each shared ancestor once. Queries return indices in document
// order even for coincident boxes and ties at a split. Neither operation allocates.
struct NavigationIndex {
    struct Node {
        SpatialBox box;
        u32 first, count, parent, dirty;
    };
    std::span<SpatialBox> boxes;
    std::span<Node> nodes;
    std::span<u32> order, leaf, bits;
    static constexpr u32 all = UINT32_MAX - 1u;

    SpatialBox fit(std::span<const u32> ids) const noexcept {
        SpatialBox box = boxes[ids.front()];
        for (u32 i : ids.subspan(1)) box.include(boxes[i]);
        return box;
    }
    void build() {
        for (auto& box : boxes) box.expandInvalid();
        nodes[0].parent = 0;
        spatial::buildMedian(order, [&](u32 i, std::span<const u32> ids) {
            const auto b = nodes[i].box = fit(ids);
            return b.finite() ? spatial::longest(b.hi - b.lo) : spatial::InOrder;
        }, [&](u32 i, spatial::Axis axis) {
            const auto& b = boxes[i];
            return spatial::component(b.lo,axis)*0.5 + spatial::component(b.hi,axis)*0.5;
        }, [&](u32 i, u32 first, u32 count) {
            auto& n = nodes[i];
            n.first = first;
            n.count = count;
            n.dirty = 0;
            if (!count) nodes[first].parent = nodes[first+1].parent = i;
            else for (u32 k : order.subspan(first,count)) leaf[k] = i;
        });
    }

    void refit(std::span<const u32> changed) noexcept {
        if (changed.empty()) return;
        for (u32 id : changed) {
            boxes[id].expandInvalid();
            for (u32 i = leaf[id]; !nodes[i].dirty; i = nodes[i].parent) nodes[i].dirty = 1;
        }
        const auto update = [&](auto& self, u32 i) -> const SpatialBox& {
            auto& n = nodes[i];
            if (n.dirty) {
                n.dirty = 0;
                if (n.count) n.box = fit(order.subspan(n.first,n.count));
                else {
                    n.box = self(self,n.first);
                    n.box.include(self(self,n.first+1));
                }
            }
            return n.box;
        };
        update(update,0);
    }

    template<bool exact, class Classify>
    u32 query(std::span<u32> out, Classify classify) const {
        using V = ViewVolume;
        const auto relation = [&](const SpatialBox& b) {
            return b.finite() ? classify(b) : V::Partial;
        };
        const auto root = relation(nodes[0].box);
        if (root == V::Outside) return 0;
        if (root == V::Inside) return all;
        std::fill(bits.begin(),bits.end(),0u);
        const auto visit = [&](auto& self, const Node& n, V::Relation kind) -> void {
            if (kind == V::Outside) return;
            if (n.count) {
                for (u32 id : order.subspan(n.first,n.count))
                    if (!exact || kind == V::Inside || relation(boxes[id]) != V::Outside)
                        bits[id >> 5] |= 1u << (id & 31u);
            } else {
                for (const auto& child : nodes.subspan(n.first,2))
                    self(self, child, kind == V::Inside ? V::Inside : relation(child.box));
            }
        };
        visit(visit,nodes.front(),root);
        u32 count = 0;
        for (u32 i = 0; i < bits.size(); ++i)
            for (u32 mask = bits[i]; mask; mask &= mask - 1)
                out[count++] = i*32u + std::countr_zero(mask);
        return count;
    }
};

} // namespace frame::editor::view
