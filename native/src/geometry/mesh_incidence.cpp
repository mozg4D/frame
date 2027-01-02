#include "geometry/mesh_incidence.hpp"
#include "geometry/position_index.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace frame::geometry {

std::vector<u32> positionRows(std::span<const Vec3f> positions) {
    std::vector<u32> rows(positions.size());
    std::vector<u32> table(rows.size() + rows.size() / 2 + 1, kInvalidU32);
    for (u32 i = 0; i < rows.size(); ++i) {
        const auto p = positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            rows[i] = i;
            continue;
        }
        rows[i] = detail::positionRow(table, i, p, [&](u32 j) { return positions[j]; });
    }
    return rows;
}

std::vector<u32> remapHardEdges(std::span<const u32> pairs, std::span<const u32> before,
                                std::span<const u32> after) {
    if (pairs.empty() || before.empty()) return {};
    const u32 last = std::min(*std::max_element(pairs.begin(), pairs.end()), *std::max_element(before.begin(), before.end()));
    if (last == kInvalidU32 || before.size() != after.size()) return {};
    std::vector<u32> rows(static_cast<size_t>(last) + 1, kInvalidU32), out;
    for (size_t i = 0; i < before.size(); ++i)
        if (before[i] <= last) rows[before[i]] = after[i];
    out.reserve(pairs.size());
    for (size_t i = 1; i < pairs.size(); i += 2) {
        if (pairs[i - 1] > last || pairs[i] > last) continue;
        const u32 a = rows[pairs[i - 1]], b = rows[pairs[i]];
        if (a != kInvalidU32 && b != kInvalidU32) { out.push_back(a); out.push_back(b); }
    }
    return out;
}

EdgeSet hardEdgeSet(std::span<const u32> rows, std::span<const u32> pairs) {
    EdgeSet set;
    set.reserve(pairs.size() / 2);
    for (size_t i = 1; i < pairs.size(); i += 2) {
        const u32 a = pairs[i - 1], b = pairs[i];
        if (a < rows.size() && b < rows.size() && rows[a] != rows[b])
            set.insert(edgeKey(rows[a], rows[b]));
    }
    return set;
}

std::vector<u32> edgeMates(std::span<const u32> indices, std::span<const u32> rows,
                           std::span<const u8> faceValid) {
    std::vector<u32> mate(indices.size(), omitted);
    std::vector<u32> table(indices.size() + indices.size() / 3 + 1, kInvalidU32);
    auto key = [&](u32 c) {
        const u32 a = indices[c], b = indices[nextCorner(c)];
        return rows.empty() ? edgeKey(a, b) : edgeKey(rows[a], rows[b]);
    };
    for (u32 c = 0; c < indices.size(); ++c) {
        if (!faceValid.empty() && !faceValid[c / 3]) continue;
        const u64 k = key(c);
        const u32 first = detail::findRow(table, k, c, [&](u32 j) { return key(j) == k; });
        if (first == c) mate[c] = boundary;
        else if (mate[first] == boundary) {
            mate[first] = c;
            mate[c] = first;
        } else if (mate[first] != multiple) {
            mate[mate[first]] = omitted;
            mate[first] = multiple;
        }
    }
    return mate;
}

void OpticalVolume::add(Vec3f a, Vec3f b, Vec3f c) {
    // Opposite directed edges cancel across shading and UV seams. Stream two
    // independent edge sums to avoid a second adjacency table per render mesh.
    auto edge = [&](u64 u, u64 v) {
        if (u == v) return;
        const u64 lo = std::min(u, v), hi = std::max(u, v);
        const u64 first = detail::mixRow(lo ^ std::rotl(hi, 29));
        const u64 second = detail::mixRow(hi + std::rotl(lo, 17));
        if (u < v) {
            balance += first;
            check   += second;
        } else {
            balance -= first;
            check   -= second;
        }
    };
    const auto key = [](Vec3f p) { return detail::mixRow(detail::positionKey(p)); };
    const u64 i = key(a), j = key(b), k = key(c);
    edge(i, j);
    edge(j, k);
    edge(k, i);

    // Rebase first, then accumulate in double. A change of model units or
    // distance from the origin must not turn a volume into thin glass.
    if (!triangles++) origin = {a.x, a.y, a.z};
    auto relative = [&](Vec3f p) { return Vec3d{p.x, p.y, p.z} - origin; };
    const f64 term = dot(relative(a), cross(relative(b), relative(c))) - correction;
    const f64 next = sum + term;
    correction = (next - sum) - term;
    sum = next;
}

ShellWinding OpticalVolume::winding() const {
    if (triangles < 4 || balance || check || !std::isfinite(sum) || sum == 0) return ShellWinding::Open;
    return sum > 0 ? ShellWinding::Outward : ShellWinding::Inward;
}

Topology inspectTopology(std::span<const Vec3f> positions, std::span<const u32> indices,
                         f64 angle, std::optional<std::span<const u32>> patchHard, bool detail,
                         std::vector<u32>* firstRows) {
    Topology out;
    auto rows = positionRows(positions);
    for (u32 i = 0; i < rows.size(); ++i) out.uniqueVertices += rows[i] == i;
    const auto mate = edgeMates(indices, rows);
    const auto hard = hardEdgeSet(rows, patchHard.value_or(std::span<const u32>{}));
    const f32 threshold = polygonCreaseCos(angle);
    auto vertex = [&](u32 c) { return rows[indices[c]]; };
    auto point = [&](u32 c) {
        const Vec3f p = positions[indices[c]];
        return Vec3d{p.x, p.y, p.z};
    };
    std::vector<Vec3d> normals(indices.size() / 3);
    for (u32 f = 0; f < normals.size(); ++f) {
        const auto a = point(3 * f), b = point(3 * f + 1), c = point(3 * f + 2);
        const auto n = cross(b - a, c - a);
        const auto len = length(n);
        if (len > 0) normals[f] = n * (1.0 / len);
        else if (detail) out.degenerate.push_back(f);
        if (detail) out.signedVolume += dot(a, cross(b, c)) / 6.0;
    }
    for (u32 c = 0; c < mate.size(); ++c) {
        const u32 m = mate[c];
        if (m == omitted || m < c) continue;
        ++out.edges;
        const u32 a = vertex(c), b = vertex(nextCorner(c));
        const Topology::Edge edge{std::min(a, b), std::max(a, b)};
        if (m == boundary) {
            ++out.boundaries;
            if (detail) out.boundary.push_back(edge);
        } else if (m == multiple) {
            ++out.nonmanifolds;
            if (detail) out.nonmanifold.push_back(edge);
        } else {
            const bool reversed = a == vertex(m);
            out.orientationWarnings += reversed;
            const auto n = normals[c / 3], other = normals[m / 3];
            if (dot(n, n) == 0 || dot(other, other) == 0) continue;
            const auto d = dihedralCos(n, other, reversed);
            const bool crease = patchHard ? hard.contains(edgeKey(a, b)) : static_cast<f32>(d) < threshold;
            if (crease) {
                ++out.hard;
                if (indices[c] == indices[reversed ? m : nextCorner(m)] &&
                    indices[nextCorner(c)] == indices[reversed ? nextCorner(m) : m]) ++out.aliasMismatches;
            } else ++out.soft;
            if (detail) {
                const auto degrees = std::acos(std::clamp(d, -1., 1.)) * (180. / std::numbers::pi);
                out.maxAngle = std::max(out.maxAngle, degrees);
                if (crease) out.creases.push_back({edge, {c / 3, m / 3}, degrees});
            }
        }
    }
    if (firstRows) *firstRows = std::move(rows);
    return out;
}

} // namespace frame::geometry
