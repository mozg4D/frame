#include "geometry/planar_triangulation.hpp"

#include <map>
#include <numeric>

namespace frame::planar {

namespace {
// Each product contributes at most two non-overlapping binary64 terms.
template<size_t N>
struct Expansion {
    double terms[N];
    unsigned n = 0;
    void add(double x) {
        unsigned k = 0;
        for (unsigned i = 0; i < n; ++i) {
            const double y = terms[i], sum = x + y, dx = sum - y;
            const double residual = (x - dx) + (y - (sum - dx));
            if (residual != 0) terms[k++] = residual;
            x = sum;
        }
        if (x != 0) terms[k++] = x;
        n = k;
    }
    void product(double x, double y) {
        const double p = x * y;
        add(std::fma(x, y, -p));
        add(p);
    }
    int sign() const { return n == 0 ? 0 : (terms[n-1] > 0 ? 1 : -1); }
};

using Area = Expansion<6 * 2>;
Area exactArea(Vec2d a, Vec2d b, Vec2d c) {
    Area s;
    s.product(a.x, b.y); s.product(b.x, c.y); s.product(c.x, a.y);
    s.product(-a.y, b.x); s.product(-b.y, c.x); s.product(-c.y, a.x);
    return s;
}

template<typename... T>
void normalizeAxis(T&... coords) {
    const double largest = std::max({std::abs(coords)...});
    if (largest == 0) return;
    const int e = std::ilogb(largest);
    if (e < -180 || e > 180) ((coords = std::scalbn(coords, -e)), ...);
}
} // namespace

int preciseTurn(Vec2d a, Vec2d b, Vec2d c) {
    normalizeAxis(a.x, b.x, c.x);
    normalizeAxis(a.y, b.y, c.y);
    return exactArea(a, b, c).sign();
}

bool lowersCrossing(Vec2d a, Vec2d b, Vec2d u, Vec2d v, Vec2d x, Vec2d y) {
    // Lift each vertex p to max(0, orient(a,b,p)). At the intersection
    // of the diagonals, both barycentric denominators are the quad area.
    // Every accepted flip strictly lowers the interpolated surface there.
    // A non-convex quad cannot hide a descent since this lift is convex.
    normalizeAxis(a.x,b.x,u.x,v.x,x.x,y.x);
    normalizeAxis(a.y,b.y,u.y,v.y,x.y,y.y);
    if (turn(a,b,u) < 0) std::swap(u,v);
    if (turn(a,b,x) < 0) std::swap(x,y);
    Expansion<2 * 12 * 12 * 2> gain;
    const auto add = [&](const Area& height, const Area& weight, int sign) {
        const int factor = sign * weight.sign();
        for (unsigned i = 0; i < height.n; ++i)
            for (unsigned j = 0; j < weight.n; ++j)
                gain.product(height.terms[i], factor * weight.terms[j]);
    };
    add(exactArea(a,b,u), exactArea(x,y,v), 1);
    add(exactArea(a,b,x), exactArea(u,v,y), -1);
    return gain.sign() > 0;
}

namespace {

struct Edge { u32 from, to; };

// The lexicographic sweep treats vertical segments as infinitesimally tilted.
// Edges in the tree overlap in sweep extent and cannot cross. Compare at the
// later start, where one endpoint is known exactly, without interpolating y.
struct Order {
    using is_transparent = void;
    std::span<const Vec2d> points;
    bool before(u32 i, u32 j) const {
        const auto a = points[i], b = points[j];
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    }
    int side(Edge e, u32 v) const { return turn(points[e.from], points[e.to], points[v]); }
    bool operator()(Edge e, u32 v) const { return side(e, v) > 0; }
    bool operator()(u32 v, Edge e) const { return side(e, v) < 0; }
    bool operator()(Edge a, Edge b) const {
        if (a.from == b.from) return side(a, b.to) > 0;
        return before(a.from, b.from) ? side(a, b.from) > 0 : side(b, a.from) < 0;
    }
    bool separated(Edge a, Edge b) const {
        if (a.to == b.to) return true;
        return before(a.to, b.to) ? side(b, a.to) < 0 : side(a, b.to) > 0;
    }
};

struct RingLinks { u32 prev, next; };
struct Chain {
    bool lower;
    std::vector<u32> path; // excludes the segment's start
};

struct Builder {
    Order order;
    std::vector<u32>& out;
    std::vector<u8>* boundary;
    std::vector<RingLinks> links;
    void emit(u32 a, u32 b, u32 c) {
        out.push_back(a); out.push_back(b); out.push_back(c);
        if (boundary) {
            auto rim = [&](u32 i, u32 j) { return unsigned(links[i].next == j || links[j].next == i); };
            boundary->push_back(u8(rim(b, c) | (rim(c, a) << 1) | (rim(a, b) << 2)));
        }
    }

    // An ordered set of rays in one open half-plane proves a fan, including
    // the common convex import case. Keep authored face corner order cyclic.
    bool fan() {
        const auto p = order.points;
        const auto last = u32(p.size() - 1);
        auto triangle = [&](u32 a, u32 b, u32 c, int sign) {
            if (sign < 0) std::swap(b, c);
            emit(a, b, c);
        };
        const int sign = turn(p[last], p[0], p[1]);
        if (last == 3) {
            // A split edge can give a four-corner face one straight angle.
            // Prefer the original 3-1 diagonal, otherwise start at edge 0-1.
            if (sign && turn(p[1], p[2], p[3]) == sign) {
                triangle(3, 0, 1, sign);
                triangle(1, 2, 3, sign);
            } else {
                const int other = turn(p[0], p[1], p[2]);
                if (!other || turn(p[0], p[2], p[3]) != other) return false;
                triangle(0, 1, 2, other);
                triangle(0, 2, 3, other);
            }
            return true;
        }
        if (!sign) return false;
        for (u32 i = 2; i < last; ++i)
            if (turn(p[last], p[i - 1], p[i]) != sign || turn(p[last], p[0], p[i]) != sign)
                return false;
        for (u32 i = 1; i < last - 1; ++i) triangle(last, i - 1, i, sign);
        triangle(last - 2, last - 1, last, sign);
        return true;
    }

    bool sweep(Crossing* crossing) {
        const auto reject = [&](Edge a, Edge b) {
            if (crossing) {
                const auto start = [&](Edge e) { return links[e.from].next == e.to ? e.from : e.to; };
                *crossing = {start(a), start(b)};
            }
            return false;
        };
        const auto p = order.points;
        std::vector<u32> events(p.size());
        std::iota(events.begin(), events.end(), 0u);
        std::sort(events.begin(), events.end(), [&](u32 a, u32 b) { return order.before(a, b); });
        for (size_t i = 1; i < events.size(); ++i)
            if (!order.before(events[i - 1], events[i])) return false;

        // Each filled interval has two unfinished chains sharing their tip.
        // An event closes incoming chains and extends only the adjacent chains
        // facing the filled region. Splits and merges need no artificial edges.
        std::map<Edge, Chain, Order> active(order);
        for (u32 v : events) {
            auto advance = [&](auto it, bool close) {
                auto& [lower, path] = it->second;
                while (!path.empty()) {
                    u32 a = path.size() == 1 ? it->first.from : path[path.size() - 2];
                    u32 b = path.back();
                    if (!lower) std::swap(a, b);
                    if (turn(p[a], p[v], p[b]) <= 0) break;
                    emit(a, v, b);
                    path.pop_back();
                }
                if (close) return path.empty();
                path.push_back(v);
                return true;
            };
            Edge next[2]{};
            unsigned count = 0;
            for (u32 w : {links[v].prev, links[v].next})
                if (order.before(v, w)) next[count++] = {v, w};
            auto high = active.lower_bound(v);
            for (unsigned i = count; i < 2; ++i) {
                if (high == active.end() || high->first.to != v || !advance(high, true)) return false;
                high = active.erase(high);
            }
            auto low = high == active.begin() ? active.end() : std::prev(high);
            if (low != active.end() && order.side(low->first, v) <= 0)
                return reject(low->first, {v, links[v].next});
            if (high != active.end() && order.side(high->first, v) >= 0)
                return reject(high->first, {v, links[v].next});
            const bool aboveLow = low != active.end() && low->second.lower;
            if (aboveLow) advance(low, false);
            if (high != active.end() && !high->second.lower) advance(high, false);

            // Check every newly adjacent pair up to its earlier endpoint.
            if (count == 0) {
                if (low != active.end() && high != active.end() && !order.separated(low->first, high->first))
                    return reject(low->first, high->first);
                continue;
            }
            if (count == 2) {
                const int direction = order.side(next[0], next[1].to);
                if (!direction) return false;
                if (direction < 0) std::swap(next[0], next[1]);
            }
            if (low != active.end() && !order.separated(low->first, next[0])) return reject(low->first, next[0]);
            if (high != active.end() && !order.separated(next[count - 1], high->first)) return reject(next[count - 1], high->first);
            active.emplace_hint(high, next[0], Chain{!aboveLow, {}});
            if (count == 2) active.emplace_hint(high, next[1], Chain{aboveLow, {}});
        }
        return active.empty() && !out.empty();
    }
};
} // namespace

bool triangulate(std::span<const Vec2d> points, std::span<const u32> ends,
                 std::vector<u32>& indices, std::vector<u8>* boundary, Crossing* crossing) {
    if (crossing) *crossing = {};
    indices.clear();
    if (boundary) boundary->clear();
    if (points.size() < 3 || points.size() > UINT32_MAX || points.size() - 2 > indices.max_size() / 3)
        return false;
    for (auto [x, y] : points)
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
    const u32 size = u32(points.size());
    if (ends.empty()) ends = {&size, 1};
    if (ends.back() != size) return false;
    Builder builder{{points}, indices, boundary, {}};
    indices.reserve((points.size() - 2) * 3);
    if (ends.size() == 1 && !boundary && builder.fan()) return true;
    builder.links.resize(size);
    u32 start = 0;
    for (u32 end : ends) {
        if (end > size || end <= start || end - start < 3) return false;
        for (u32 i = start; i < end; ++i)
            builder.links[i] = {i == start ? end - 1 : i - 1, i + 1 == end ? start : i + 1};
        start = end;
    }
    if ((ends.size() == 1 && boundary && builder.fan()) || builder.sweep(crossing)) return true;
    indices.clear();
    if (boundary) boundary->clear();
    return false;
}

} // namespace frame::planar
