#pragma once

#include "geometry/canonical_mesh.hpp"
#include "geometry/triangle_rings.hpp"

#include <array>
#include <optional>
#include <unordered_set>

namespace frame::geometry {

// First exact Float32 position row. UVs, normals and signed zeros do not
// separate coordinates. Authored vertex IDs remain independent.
std::vector<u32> positionRows(std::span<const Vec3f> positions);

constexpr u64 edgeKey(u32 x, u32 y) {
    return x < y ? (u64{x} << 32) | y : (u64{y} << 32) | x;
}

std::vector<u32> remapHardEdges(std::span<const u32> pairs, std::span<const u32> before,
                                std::span<const u32> after);

using EdgeSet = std::unordered_set<u64>;
EdgeSet hardEdgeSet(std::span<const u32> rows, std::span<const u32> pairs);

// Empty rows preserve original vertex IDs. Each corner names its outgoing edge.
// A non-manifold edge keeps one representative without joining smoothing fans.
constexpr u32 boundary = kInvalidU32, multiple = boundary - 1, omitted = boundary - 2;
std::vector<u32> edgeMates(std::span<const u32> indices, std::span<const u32> rows = {},
                           std::span<const u8> faceValid = {});

inline f64 dihedralCos(Vec3d a, Vec3d b, bool sameDirection) {
    const f64 d = dot(a, b);
    return sameDirection ? -d : d;
}

// Streaming optical classification for DXR and WebGPU. Visibility and
// selection are always two-sided. Topology diagnostics use exact edge mates.
class OpticalVolume {
    Vec3d origin{};
    f64 sum = 0, correction = 0;
    u64 balance = 0, check = 0;
    size_t triangles = 0;
public:
    void add(Vec3f a, Vec3f b, Vec3f c);
    ShellWinding winding() const;
};

struct Topology {
    using Edge = std::array<u32, 2>;
    struct Crease { Edge vertices, faces; f64 angle; };
    u32 uniqueVertices = 0, edges = 0, orientationWarnings = 0;
    u32 boundaries = 0, nonmanifolds = 0, hard = 0, soft = 0, aliasMismatches = 0;
    f64 maxAngle = 0, signedVolume = 0;
    std::vector<Edge> boundary, nonmanifold;
    std::vector<u32> degenerate;
    std::vector<Crease> creases;
};

// Validated triangle lists in caller units. Optional cross-tangent edges
// supersede angle classification. Summary-only callers skip the lists.
Topology inspectTopology(std::span<const Vec3f> positions, std::span<const u32> indices,
                         f64 angle, std::optional<std::span<const u32>> patchHard, bool detail,
                         std::vector<u32>* firstRows = nullptr);

} // namespace frame::geometry
