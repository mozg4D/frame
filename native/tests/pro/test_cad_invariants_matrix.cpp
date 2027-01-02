// Deterministic, standalone portable C++23 CAD invariant matrix.
// Build/link commands and reproduced failures: work/pro-w3g-cad-invariants.md.
// This tests the production CPU core, not Windows input, DX12 or GPU kernels.
// Assertions remain enabled with NDEBUG. Exit: 0 pass, 1 invariant failure,
// 2 invalid CLI. --case=N runs exactly one independently initialized scenario.

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/primitives.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_line_cut.hpp"
#include "tests/spline_fixture.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace pro_w3g {
using namespace frame;

struct CaseAbort {};

std::string jsonString(std::string_view value) {
    std::ostringstream s;
    s << '"';
    for (unsigned char c : value) {
        switch (c) {
        case '"': s << "\\\""; break;
        case '\\': s << "\\\\"; break;
        case '\n': s << "\\n"; break;
        case '\r': s << "\\r"; break;
        case '\t': s << "\\t"; break;
        default:
            if (c < 32) s << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c) << std::dec;
            else s << static_cast<char>(c);
        }
    }
    s << '"';
    return s.str();
}

struct Coverage { u64 attempted = 0, effective = 0; };
struct Failure {
    int step = 0;
    std::string invariant, detail, severity;
};

struct CaseContext {
    int caseId = 0;
    int stepIndex = 0;
    u64 checks = 0;
    bool verbose = false;
    std::vector<std::string> trace;
    std::vector<Failure> failures;
    std::map<std::string, Coverage> coverage;

    void step(std::string label) {
        ++stepIndex;
        trace.push_back(std::move(label));
        if (verbose) std::cout << "[STEP] case=" << caseId << " step=" << stepIndex << ' ' << trace.back() << '\n';
    }
    bool check(bool ok, std::string invariant, std::string detail = {}, std::string severity = "P1") {
        ++checks;
        if (!ok) {
            failures.push_back({stepIndex, std::move(invariant), std::move(detail), std::move(severity)});
            // JSON retains every failure; concise console output is bounded.
            if (verbose || failures.size() <= 8) {
                const auto& f = failures.back();
                std::cout << "[FAIL] case=" << caseId << " step=" << f.step << ' ' << f.severity
                          << ' ' << f.invariant << ": " << f.detail << '\n';
            }
        }
        return ok;
    }
    void require(bool ok, std::string invariant, std::string detail = {}, std::string severity = "P1") {
        if (!check(ok, std::move(invariant), std::move(detail), std::move(severity))) throw CaseAbort{};
    }
    void hit(std::string operation, bool effective = true) {
        auto& n = coverage[std::move(operation)];
        ++n.attempted;
        n.effective += effective ? 1u : 0u;
    }
};

// Field-wise encoding avoids struct padding, approximate comparisons, hash-only
// equality and the accidental omission of UVs, face masks or custom projections.
struct ExactBytes {
    std::vector<u8> data;
    template <class T> requires std::is_arithmetic_v<T>
    void put(T v) {
        const auto b = std::bit_cast<std::array<u8, sizeof(T)>>(v);
        data.insert(data.end(), b.begin(), b.end());
    }
    void put(const std::string& v) { put(static_cast<u64>(v.size())); data.insert(data.end(), v.begin(), v.end()); }
    void put(Vec2f v) { put(v.x); put(v.y); }
    void put(Vec3f v) { put(v.x); put(v.y); put(v.z); }
    void put(Vec3d v) { put(v.x); put(v.y); put(v.z); }
    void put(const Mat4d& v) { for (double n : v.m) put(n); }
    void put(BoundingSphere4f v) { put(v.x); put(v.y); put(v.z); put(v.r); }
    template <class T> void put(const std::vector<T>& v) {
        put(static_cast<u64>(v.size()));
        for (const auto& n : v) put(n);
    }
};

std::vector<u8> meshBytes(const CanonicalMesh& m) {
    ExactBytes b;
    b.put(m.name); b.put(m.positions); b.put(m.normals); b.put(m.uvs); b.put(m.indices);
    b.put(m.vertexEdgeFlags); b.put(m.vertexSoftWeights); b.put(m.triEdgeFlags);
    b.put(m.triCurvatureMask); b.put(m.triCellIds); b.put(m.triMaterialIds.wide());
    m.triMaterialIds.visit([&](const auto& slots){ b.put(slots); });
    b.put(m.materialPalette);
    b.put(m.hasAuthoredUv); b.put(m.hasCustomUvProjection); b.put(m.uvProjectionMatrix); b.put(m.creaseAngleDeg);
    b.put(m.bounds.min); b.put(m.bounds.max); b.put(m.sphere);
    return std::move(b.data);
}
bool meshExact(const CanonicalMesh& a, const CanonicalMesh& b) { return meshBytes(a) == meshBytes(b); }
u64 meshFingerprint(const CanonicalMesh& m) {
    u64 h = 14695981039346656037ull;
    for (u8 b : meshBytes(m)) { h ^= b; h *= 1099511628211ull; }
    return h; // Diagnostics only; equality never relies on this hash.
}

bool finiteVec(Vec3f p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
bool finiteMatrix(const Mat4d& m) { return std::all_of(std::begin(m.m), std::end(m.m), [](double x) { return std::isfinite(x); }); }

bool checkMesh(CaseContext& t, const CanonicalMesh& m, const std::string& label) {
    bool safe = true;
    safe &= t.check(m.indices.size() % 3 == 0, "mesh.triangle_arity", label);
    safe &= t.check(std::all_of(m.positions.begin(), m.positions.end(), finiteVec), "mesh.positions.finite", label);
    safe &= t.check(std::all_of(m.indices.begin(), m.indices.end(), [&](u32 i) { return i < m.positions.size(); }), "mesh.indices.in_range", label);
    safe &= t.check(std::all_of(m.normals.begin(), m.normals.end(), finiteVec), "mesh.normals.finite", label);
    safe &= t.check(std::all_of(m.uvs.begin(), m.uvs.end(), [](Vec2f p) { return std::isfinite(p.x) && std::isfinite(p.y); }), "mesh.uvs.finite", label);
    safe &= t.check(finiteVec(m.bounds.min) && finiteVec(m.bounds.max) && std::isfinite(m.sphere.x) &&
                    std::isfinite(m.sphere.y) && std::isfinite(m.sphere.z) && std::isfinite(m.sphere.r) && m.sphere.r >= 0,
                    "mesh.bounds.finite", label);
    t.check(finiteMatrix(m.uvProjectionMatrix) && std::isfinite(m.creaseAngleDeg), "mesh.metadata.finite", label);
    const auto vertexChannel = [&](size_t n, const char* channel) {
        return t.check(n == 0 || n == m.positions.size(), std::string("mesh.channel.") + channel,
                       label + " size=" + std::to_string(n) + " vertices=" + std::to_string(m.positions.size()));
    };
    vertexChannel(m.normals.size(), "normals"); vertexChannel(m.uvs.size(), "uvs");
    vertexChannel(m.vertexEdgeFlags.size(), "edge_flags"); vertexChannel(m.vertexSoftWeights.size(), "soft_weights");
    const size_t tris = m.indices.size() / 3;
    const auto faceChannel = [&](size_t n, const char* channel) {
        return t.check(n == 0 || n == tris, std::string("mesh.channel.") + channel,
                       label + " size=" + std::to_string(n) + " triangles=" + std::to_string(tris));
    };
    faceChannel(m.triEdgeFlags.size(), "tri_edge_flags"); faceChannel(m.triCurvatureMask.size(), "curvature");
    faceChannel(m.triCellIds.size(), "cells"); faceChannel(m.triMaterialIds.size(), "materials");
    t.check(std::all_of(m.vertexSoftWeights.begin(), m.vertexSoftWeights.end(), [](float x) { return std::isfinite(x) && x >= 0 && x <= 1; }),
            "mesh.soft_weights.valid", label);
    t.check(m.triMaterialIds.visit([&](const auto& slots){
        return std::all_of(slots.begin(),slots.end(),[&](u32 i){ return i<=m.materialPalette.size(); });
    }),"mesh.material_palette.references",label);
    if (!safe) return false; // Never pass invalid indices/non-finite points to production topology code.

    const auto topo = mesh_edit::LogicalMeshTopology::build(m);
    bool mappingSafe = true;
    mappingSafe &= t.check(topo.vertToLogical.size() == m.positions.size(), "topology.alias_mapping.size", label);
    mappingSafe &= t.check(topo.logicalPositions.size() == topo.logicalToAliases.size(), "topology.logical_mapping.size", label);
    mappingSafe &= t.check(topo.uniqueEdges.size() == topo.edgeIncidentTris.size(), "topology.edge_mapping.size", label);
    mappingSafe &= t.check(std::all_of(topo.vertToLogical.begin(), topo.vertToLogical.end(), [&](u32 v) { return v < topo.logicalPositions.size(); }),
                           "topology.alias_mapping.range", label);
    if (!mappingSafe) return false;
    std::vector<u32> aliasUses(m.positions.size(), 0);
    bool reciprocal = true, aliasPositions = true;
    // This tolerance is the published LogicalMeshTopology positional weld,
    // not an output repair or a blanket geometric-error allowance.
    const double eps = std::max(std::max(double(m.sphere.r), 1e-3) * 1e-5, 1e-6);
    for (size_t lid = 0; lid < topo.logicalToAliases.size(); ++lid) {
        reciprocal &= !topo.logicalToAliases[lid].empty();
        for (u32 a : topo.logicalToAliases[lid]) {
            if (a >= m.positions.size()) { reciprocal = false; continue; }
            ++aliasUses[a];
            reciprocal &= topo.vertToLogical[a] == lid;
            const auto p = m.positions[a], q = topo.logicalPositions[lid];
            const double dx = double(p.x)-q.x, dy = double(p.y)-q.y, dz = double(p.z)-q.z;
            aliasPositions &= finiteVec(q) && dx*dx+dy*dy+dz*dz <= 4.0001*eps*eps;
        }
    }
    reciprocal &= std::all_of(aliasUses.begin(), aliasUses.end(), [](u32 n) { return n == 1; });
    t.check(reciprocal, "topology.alias_mapping.reciprocal", label);
    t.check(aliasPositions, "topology.alias_positions.weld_bound", label);

    using Edge = std::pair<u32, u32>;
    std::map<Edge, std::vector<u32>> expected;
    for (size_t tri = 0; tri < tris; ++tri) {
        for (size_t c = 0; c < 3; ++c) {
            const u32 a = topo.vertToLogical[m.indices[tri*3+c]];
            const u32 b = topo.vertToLogical[m.indices[tri*3+(c+1)%3]];
            if (a != b) expected[{std::min(a,b), std::max(a,b)}].push_back(static_cast<u32>(tri));
        }
    }
    std::set<Edge> seen;
    bool incidence = expected.size() == topo.uniqueEdges.size();
    for (size_t i = 0; i < topo.uniqueEdges.size(); ++i) {
        const auto e = topo.uniqueEdges[i];
        const Edge key{e.a, e.b};
        incidence &= e.a < e.b && e.b < topo.logicalPositions.size() && seen.insert(key).second;
        auto it = expected.find(key);
        auto actual = topo.edgeIncidentTris[i];
        std::sort(actual.begin(), actual.end());
        incidence &= it != expected.end() && it->second == actual;
    }
    // Production currently uses encounter order, despite the header saying
    // sorted. Integrity is intentionally order-independent and exact.
    t.check(incidence, "topology.edge_triangle_incidence.exact", label);
    return reciprocal && aliasPositions && incidence;
}

// Block 1. Portable CommandBus transactions run the shipped polygon tools;
// only edge extrusion, isotropic remesh and crease recomputation lack a public
// matching command and use the same public HistoryCustomOp seam as the app.
namespace poly {
struct Rng {
    uint64_t state;
    uint32_t next() {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return static_cast<uint32_t>((state * UINT64_C(2685821657736338717)) >> 32);
    }
    u32 choose(size_t n) { return n ? next() % static_cast<u32>(n) : 0u; }
};

std::string arrayOf(std::span<const u32> values) {
    std::string out = "[";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out += ',';
        out += std::to_string(values[i]);
    }
    return out + ']';
}
std::string edgeArray(mesh_edit::EdgeKey a, mesh_edit::EdgeKey b) {
    return "[[" + std::to_string(a.a) + "," + std::to_string(a.b) + "],[" +
           std::to_string(b.a) + "," + std::to_string(b.b) + "]]";
}
std::string oneEdgeArray(mesh_edit::EdgeKey a) {
    return "[[" + std::to_string(a.a) + "," + std::to_string(a.b) + "]]";
}

CanonicalMesh fixture(int index) {
    const float s = std::array<float, 5>{0.2f, 0.5f, 1.0f, 2.0f, 5.0f}[(index / 5) % 5];
    CanonicalMesh mesh;
    switch (index % 5) {
    case 0:
        mesh = primitives::makeCube(1.0f, 1.25f, 1.5f);
        break;
    case 1: {
        mesh = primitives::makeCube(1.0f, 1.25f, 1.5f);
        mesh_edit::ComponentSelection selection;
        selection.faces = {0, 1};
        mesh_edit::deleteSelectedComponents(mesh, selection, mesh_edit::EditMode::Polygon);
        break;
    }
    case 2: {
        // Two separate quad grids guarantee useful open boundary pairs before
        // later bridge/delete/slice combinations change their adjacency.
        mesh = primitives::makePlane(1.0f, 1.5f, 2, 2);
        auto second = mesh;
        const u32 offset = static_cast<u32>(mesh.positions.size());
        for (auto& p : second.positions) { p.x += 1.4f; p.y += 0.2f; }
        mesh.positions.insert(mesh.positions.end(), second.positions.begin(), second.positions.end());
        mesh.normals.insert(mesh.normals.end(), second.normals.begin(), second.normals.end());
        mesh.uvs.insert(mesh.uvs.end(), second.uvs.begin(), second.uvs.end());
        mesh.triEdgeFlags.insert(mesh.triEdgeFlags.end(), second.triEdgeFlags.begin(), second.triEdgeFlags.end());
        for (u32 i : second.indices) mesh.indices.push_back(i + offset);
        break;
    }
    case 3:
        mesh = primitives::makePlane(2.0f, 1.5f, 4, 3);
        for (auto& p : mesh.positions) p.y = 0.12f * p.x * p.z + 0.07f;
        break;
    default:
        mesh = primitives::makeCylinder(0.7f, 1.4f, 10);
        break;
    }
    for (auto& p : mesh.positions) p = p * s;
    mesh.name = "polygon-sequence-" + std::to_string(index);
    mesh.hasAuthoredUv = mesh.uvs.size() == mesh.positions.size();
    mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
    mesh.recomputeBounds();
    return mesh;
}

bool sameModelGeometry(const CanonicalMesh& a, const CanonicalMesh& b) {
    // Retopology/slice may append display suffixes. A changed label alone does
    // not count as effective modeling coverage.
    CanonicalMesh left = a;
    left.name = b.name;
    return meshExact(left, b);
}

void customCommit(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                  EntityId owner, const CanonicalMesh& before, const std::string& label) {
    if (meshExact(before, meshes[0])) return;
    const CanonicalMesh after = meshes[0];
    auto apply = [&scene, &meshes, owner](const CanonicalMesh& value) {
        meshes[0] = value;
        scene.setMeshIndex(owner, 0, value.sphere);
    };
    HistoryCustomOp op;
    op.approxBytes = static_cast<u64>(before.positions.size() + after.positions.size()) *
                        (sizeof(Vec3f) * 2 + sizeof(Vec2f)) +
                    static_cast<u64>(before.indices.size() + after.indices.size()) * sizeof(u32) + 1024;
    op.undoFn = [apply, before] { apply(before); };
    op.redoFn = [apply, after] { apply(after); };
    HistoryEntry entry;
    entry.label = label;
    entry.ops.push_back(std::move(op));
    scene.setMeshIndex(owner, 0, after.sphere);
    scene.commitHistory(std::move(entry));
}

std::vector<size_t> boundaryEdges(const mesh_edit::LogicalMeshTopology& topology) {
    std::vector<size_t> out;
    for (size_t i = 0; i < topology.uniqueEdges.size(); ++i)
        if (topology.edgeIncidentTris[i].size() == 1) out.push_back(i);
    return out;
}

struct Result { bool ok = false; bool rejectionPermitted = false; std::string message; };

Result operation(CaseContext& t, int op, int step, int index, Rng& rng,
                 SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                 EntityId owner, editor::CommandBus& bus, ViewportCamera& camera) {
    auto& m = meshes[0];
    const size_t triangles = m.indices.size() / 3;
    const auto topology = mesh_edit::LogicalMeshTopology::build(m);
    editor::CommandArgs args{{"id", owner}};
    std::string command = "mesh.edit";
    std::string details;
    bool mayReject = false;
    auto dispatch = [&]() {
        const auto result = bus.dispatch(command, args);
        return Result{result.ok, mayReject, result.message};
    };
    auto dispatchStep = [&](const std::string& name) {
        t.step("polygon[" + std::to_string(step) + "] " + name + details);
        return dispatch();
    };
    auto directStep = [&](const std::string& name) {
        t.step("polygon[" + std::to_string(step) + "] " + name + details + " [kernel + HistoryCustomOp]");
    };
    switch (op) {
    case 0: { // addPoint alternates exact edge and triangle-interior insertion.
        args["op"] = std::string("addPoint");
        if ((index + step) % 2 == 0 && !topology.uniqueEdges.empty()) {
            const auto edge = topology.uniqueEdges[rng.choose(topology.uniqueEdges.size())];
            args["edge"] = std::to_string(edge.a) + ':' + std::to_string(edge.b);
            args["t"] = 0.27 + 0.1 * (index % 5);
            details = " edge=" + std::get<std::string>(args["edge"]) + " t=" + std::to_string(std::get<f64>(args["t"]));
        } else {
            const u32 face = rng.choose(triangles);
            args["face"] = static_cast<i64>(face);
            args["barycentric"] = Vec3d{0.25, 0.35, 0.4};
            details = " face=" + std::to_string(face) + " bary=(.25,.35,.4)";
        }
        mayReject = triangles == 0;
        return dispatchStep("addPoint");
    }
    case 1: {
        args["op"] = std::string("lineCut");
        // A projected segment through a current triangle interior, with an
        // actual portable viewport camera. The command performs its own
        // screen-to-local ray/plane mapping and history transaction.
        const u32 f = rng.choose(triangles);
        Vec3f center{m.sphere.x, m.sphere.y, m.sphere.z};
        Vec3f n{0, 1, 0};
        if (triangles) {
            const Vec3f a = m.positions[m.indices[f * 3]], b = m.positions[m.indices[f * 3 + 1]], c = m.positions[m.indices[f * 3 + 2]];
            center = (a + b + c) * (1.0f / 3.0f);
            n = cross(b - a, c - a);
        }
        const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
        const ViewKind kind = ay >= ax && ay >= az ? ViewKind::Top : (az >= ax ? ViewKind::Right : ViewKind::Front);
        camera.setViewKind(kind);
        camera.setOrthoCenterAndHalfHeight({center.x, center.y, center.z}, std::max<double>(m.sphere.r * 1.5, 0.02));
        camera.updateMatrices(1280.0f / 720.0f, {});
        args["line"] = std::string("[590,20,690,700]");
        args["visibleOnly"] = false;
        details = " throughFace=" + std::to_string(f) + " view=" + std::to_string(static_cast<int>(kind)) + " screen=[590,20,690,700]";
        mayReject = triangles == 0;
        return dispatchStep("lineCut");
    }
    case 2: {
        args["op"] = std::string("extrude");
        const std::array<u32, 1> faces{rng.choose(triangles)};
        args["faces"] = arrayOf(faces);
        details = " faces=" + std::get<std::string>(args["faces"]) + " distance=.25";
        mayReject = triangles == 0;
        return dispatchStep("extrude.face");
    }
    case 3: {
        if (topology.uniqueEdges.empty()) {
            directStep("extrude.edge no current edge");
            return {false, true, "No edge in current mesh"};
        }
        const CanonicalMesh before = m;
        const auto boundary = boundaryEdges(topology);
        mesh_edit::ComponentSelection selection;
        selection.meshIndex = 0;
        const auto edgeIndex = boundary.empty() ? rng.choose(topology.uniqueEdges.size()) : boundary[rng.choose(boundary.size())];
        selection.edges = {topology.uniqueEdges[edgeIndex]};
        const auto edge = selection.edges[0];
        const Vec3f d = topology.logicalPositions[edge.b] - topology.logicalPositions[edge.a];
        Vec3f offset = normalize(cross(d, std::abs(d.y) < std::abs(d.x) ? Vec3f{0, 1, 0} : Vec3f{1, 0, 0}));
        offset = offset * std::max(0.025f, m.sphere.r * 0.12f);
        details = " edge=" + std::to_string(edge.a) + ':' + std::to_string(edge.b) +
                  " offset=(" + std::to_string(offset.x) + ',' + std::to_string(offset.y) + ',' + std::to_string(offset.z) + ')';
        directStep("extrude.edge");
        const u32 added = mesh_edit::extrudeSelectedEdges(m, selection, offset);
        if (added) customCommit(scene, meshes, owner, before, "Extrude Edges");
        return {added != 0, false, "edge=" + std::to_string(edge.a) + ':' + std::to_string(edge.b)};
    }
    case 4: {
        args["op"] = std::string("bridge");
        const auto boundary = boundaryEdges(topology);
        bool found = false;
        mesh_edit::EdgeKey a{}, b{};
        for (size_t i = 0; i < boundary.size() && !found; ++i) {
            a = topology.uniqueEdges[boundary[i]];
            for (size_t j = i + 1; j < boundary.size(); ++j) {
                b = topology.uniqueEdges[boundary[j]];
                if (a.a != b.a && a.a != b.b && a.b != b.a && a.b != b.b) { found = true; break; }
            }
        }
        if (!found && !topology.uniqueEdges.empty()) a = b = topology.uniqueEdges[0];
        args["edges"] = edgeArray(a, b);
        details = " edges=" + std::get<std::string>(args["edges"]);
        auto result = dispatchStep("bridge");
        // Disjoint endpoints do not guarantee an empty span. The proposed
        // quad can overlap a face or use an already occupied internal edge.
        if (result.ok) {
            t.check(found && m.indices.size() / 3 == triangles + 2, "polygon.bridge.two_faces", details);
        } else if (found) {
            result.rejectionPermitted = result.message == "Bridge needs two boundary edges with room for a new face";
        } else {
            result.rejectionPermitted = true;
        }
        return result;
    }
    case 5:
        args["op"] = std::string("closeHole");
        details = " boundaryEdges=" + std::to_string(boundaryEdges(topology).size());
        mayReject = true; // Open branching/nonplanar boundaries need not admit a cap.
        return dispatchStep("closeHole");
    case 6: {
        args["op"] = std::string("delete"); args["mode"] = std::string("vertex");
        std::vector<size_t> incident(topology.logicalVertexCount());
        for (size_t f = 0; f < triangles; ++f) {
            std::set<u32> vertices;
            for (int c = 0; c < 3; ++c) vertices.insert(topology.vertToLogical[m.indices[f * 3 + c]]);
            for (u32 v : vertices) ++incident[v];
        }
        u32 vertex = kInvalidU32;
        size_t best = triangles;
        for (u32 v = 0; v < incident.size(); ++v)
            if (incident[v] && incident[v] < best && triangles - incident[v] >= 3) { vertex = v; best = incident[v]; }
        const std::array<u32, 1> vertices{vertex};
        args["vertices"] = arrayOf(vertices);
        details = " vertices=" + std::get<std::string>(args["vertices"]);
        mayReject = vertex == kInvalidU32;
        return dispatchStep("delete.vertex");
    }
    case 7: {
        args["op"] = std::string("delete"); args["mode"] = std::string("edge");
        size_t picked = topology.uniqueEdges.size(), best = triangles;
        for (size_t i = 0; i < topology.uniqueEdges.size(); ++i)
            if (!topology.edgeIncidentTris[i].empty() && topology.edgeIncidentTris[i].size() < best && triangles - topology.edgeIncidentTris[i].size() >= 3) {
                picked = i; best = topology.edgeIncidentTris[i].size();
            }
        const auto edge = picked < topology.uniqueEdges.size() ? topology.uniqueEdges[picked] : mesh_edit::EdgeKey{kInvalidU32 - 1, kInvalidU32};
        args["edges"] = oneEdgeArray(edge);
        details = " edges=" + std::get<std::string>(args["edges"]);
        mayReject = picked == topology.uniqueEdges.size();
        return dispatchStep("delete.edge");
    }
    case 8: {
        args["op"] = std::string("delete"); args["mode"] = std::string("polygon");
        const std::array<u32, 1> faces{triangles > 3 ? rng.choose(triangles) : kInvalidU32};
        args["faces"] = arrayOf(faces);
        details = " faces=" + std::get<std::string>(args["faces"]);
        mayReject = triangles <= 3;
        return dispatchStep("delete.face");
    }
    case 9: {
        const CanonicalMesh before = m;
        directStep("subdivide levels=1 smoothLoop=true");
        CanonicalMesh output;
        const bool ok = cad::subdivideMesh(m, 1u, true, output);
        if (ok) { m = std::move(output); customCommit(scene, meshes, owner, before, "Subdivide Mesh"); }
        return {ok, triangles == 0, "subdivide"};
    }
    case 10: {
        const CanonicalMesh before = m;
        directStep("taubinSmooth iterations=3 lambda=.45 mu=-.47 preserveBoundary=true");
        const bool ok = cad::smoothMeshTaubin(m, 3u);
        if (ok) customCommit(scene, meshes, owner, before, "Smooth Mesh");
        return {ok, triangles == 0, "taubinSmooth"};
    }
    case 11:
        args["op"] = std::string("slice");
        // The current command rejects an empty positive-half result. Such a
        // rejection is permitted only when the independent bounds show no
        // strictly positive input; it must still be atomic and history-free.
        mayReject = triangles == 0 || std::none_of(m.positions.begin(), m.positions.end(),
                        [&](Vec3f p) { return p.y > std::max(m.sphere.r * 1e-5f, 1e-6f); });
        return dispatchStep("slice plane=y0 positiveHalf=true cap=true");
    case 12: {
        const CanonicalMesh before = m;
        const f64 angle = 38.0 + (index % 5) * 5.0;
        details = " angle=" + std::to_string(angle);
        directStep("qem");
        cad::RetopoParams params{};
        params.targetRatio = static_cast<f32>(std::clamp(1.0 - angle / 120.0, 0.2, 0.95));
        params.lockBoundaryVertices = true;
        CanonicalMesh output;
        const bool ok = cad::retopologizeQem(m, params, output);
        if (ok) { m = std::move(output); customCommit(scene, meshes, owner, before, "Retopologize Mesh"); }
        return {ok, triangles == 0, "qem"};
    }
    case 13: {
        const CanonicalMesh before = m;
        const float target = std::max(m.sphere.r * 0.42f, 0.025f);
        details = " targetEdgeLength=" + std::to_string(target) + " iterations=1 preserveHardEdges=true";
        directStep("isotropicRemesh");
        CanonicalMesh output;
        const bool ok = cad::isotropicRemesh(m, target, 1, true, output);
        if (ok) { m = std::move(output); customCommit(scene, meshes, owner, before, "Isotropic Remesh"); }
        return {ok, triangles == 0, "isotropicRemesh"};
    }
    case 14: {
        const CanonicalMesh before = m;
        const float angle = 22.0f + 22.0f * ((index + step) % 4);
        details = " creaseAngle=" + std::to_string(angle);
        directStep("recomputeCreaseNormals");
        m.creaseAngleDeg = angle;
        mesh_edit::recomputeCreaseNormalsPreservingUvs(m);
        customCommit(scene, meshes, owner, before, "Recompute Crease Normals");
        return {true, false, "recomputeCreaseNormalsPreservingUvs"};
    }
    }
    return {false, false, "Unknown polygon operation"};
}
} // namespace poly

void runPolygonCase(CaseContext& t, int localIndex) {
    static constexpr std::array<const char*, 15> names{
        "addPoint", "lineCut", "extrude.face", "extrude.edge", "bridge", "closeHole",
        "delete.vertex", "delete.edge", "delete.face", "subdivide", "taubinSmooth", "slice",
        "qem", "isotropicRemesh", "recomputeCreaseNormals"};
    const uint64_t seed = UINT64_C(0x5733475000000001) + static_cast<uint64_t>(localIndex) * UINT64_C(0x9e3779b97f4a7c15);
    poly::Rng rng{seed};
    std::vector<CanonicalMesh> meshes{poly::fixture(localIndex)};
    SceneStore scene;
    scene.setCanonicalMeshesRef(&meshes);
    EntityCreateDesc desc;
    desc.guid = Guid128{seed, UINT64_C(0x573347504f4c5900)};
    desc.name = "Polygon chain"; desc.kind = EntityKind::Mesh; desc.meshIndex = 0; desc.localSphere = meshes[0].sphere;
    const EntityId owner = scene.createEntity(desc);
    const std::array<EntityId, 1> selection{owner};
    scene.setSelection(selection);
    ViewportCamera camera(ViewKind::Top);
    editor::HostViewportAccessor viewport;
    viewport.getActive = [&](ViewportCamera& out, u32& w, u32& h) { out = camera; w = 1280; h = 720; return true; };
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, nullptr, &meshes, nullptr, viewport);
    scene.clearHistory();
    t.step("polygon fixture=" + std::to_string(localIndex % 5) + " seed=" + std::to_string(seed));
    t.require(checkMesh(t, meshes[0], "initial polygon"), "polygon.initial.safe");
    const CanonicalMesh initial = meshes[0];
    std::vector<CanonicalMesh> states{initial};
    size_t cursor = 0;
    const int count = 10 + localIndex % 16;
    auto checkState = [&](size_t expected, const std::string& label) {
        t.check(meshExact(meshes[0], states[expected]), "polygon.history.exact", label +
                " expected=" + std::to_string(meshFingerprint(states[expected])) +
                " actual=" + std::to_string(meshFingerprint(meshes[0])));
        t.require(checkMesh(t, meshes[0], label), "polygon.history.safe", label);
        t.check(scene.undoDepth() == expected && scene.redoDepth() == states.size() - expected - 1,
                "polygon.history.depth", label);
    };
    for (int step = 0; step < count; ++step) {
        const int op = (localIndex + 7 * step) % static_cast<int>(names.size());
        const CanonicalMesh before = meshes[0];
        const u32 depth = scene.undoDepth(), redoDepth = scene.redoDepth();
        const auto revision = scene.structureRevision();
        const auto result = poly::operation(t, op, step + 1, localIndex, rng, scene, meshes, owner, bus, camera);
        const bool exactChanged = !meshExact(before, meshes[0]);
        const bool effective = !poly::sameModelGeometry(before, meshes[0]);
        if (op == 11 && !before.indices.empty() && before.bounds.min.y >= 0.0f) {
            t.check(result.ok && !exactChanged && scene.structureRevision() == revision,
                    "polygon.slice.retained_half_unchanged", before.name);
            t.check(scene.undoDepth() == depth && scene.redoDepth() == redoDepth,
                    "polygon.slice.history_unchanged", before.name);
        }
        t.hit(std::string("polygon.") + names[op], effective);
        t.check(result.ok || result.rejectionPermitted, "polygon.operation.accepted", result.message);
        t.require(checkMesh(t, meshes[0], names[op]), "polygon.operation.safe", names[op]);
        if (!result.ok) {
            t.check(!exactChanged, "polygon.rejection.atomic", names[op]);
            t.check(scene.undoDepth() == depth && scene.redoDepth() == redoDepth,
                    "polygon.rejection.history", names[op]);
        } else {
            t.check(exactChanged || scene.undoDepth() == depth,
                    "polygon.noop.no_history", names[op], "P2");
            if (exactChanged) {
                t.check(scene.undoDepth() == depth + 1, "polygon.edit.one_history", names[op]);
                t.check(scene.redoDepth() == 0, "polygon.edit.clears_redo", names[op]);
            }
        }
        if (scene.undoDepth() == depth + 1) {
            states.resize(cursor + 1);
            states.push_back(meshes[0]);
            ++cursor;
        } else {
            t.check(scene.undoDepth() == depth, "polygon.unexpected_history_delta", names[op]);
            t.check(meshExact(meshes[0], states[cursor]), "polygon.unrecorded_change", names[op]);
        }
        // Probe the last edit after each third operation; a later modeling
        // command therefore consumes geometry that has crossed Undo AND Redo.
        if (step % 3 == 2 && cursor) {
            t.step("polygon intermediate undo after modeling step " + std::to_string(step + 1));
            const bool undone = scene.undo(); t.hit("polygon.undo", undone);
            t.require(undone, "polygon.undo.available"); --cursor; checkState(cursor, "intermediate undo");
            t.step("polygon intermediate redo after modeling step " + std::to_string(step + 1));
            const bool redone = scene.redo(); t.hit("polygon.redo", redone);
            t.require(redone, "polygon.redo.available"); ++cursor; checkState(cursor, "intermediate redo");
        }
        // Leave an edit undone before the next modeling operation to exercise
        // real branch replacement, not only immediate undo/redo pairs.
        if (step % 7 == 5 && step + 1 < count && cursor) {
            t.step("polygon branch undo after modeling step " + std::to_string(step + 1));
            const bool undone = scene.undo(); t.hit("polygon.undo", undone);
            t.require(undone, "polygon.branch.undo"); --cursor; checkState(cursor, "branch undo");
        }
        t.require(meshes[0].indices.size() <= 300000, "polygon.fixture.resource_bound",
                  "A compact 10-25 operation chain exceeded 100k triangles");
    }
    t.check(count >= 10 && count <= 25, "polygon.chain.length");
    while (cursor) {
        t.step("polygon full undo to state " + std::to_string(cursor - 1));
        const bool ok = scene.undo(); t.hit("polygon.undo", ok);
        t.require(ok, "polygon.full_undo.available"); --cursor; checkState(cursor, "full undo");
    }
    t.check(meshExact(meshes[0], initial), "polygon.full_undo.initial_exact");
    t.step("polygon undo on empty stack");
    t.check(!scene.undo() && meshExact(meshes[0], initial), "polygon.empty_undo.noop");
    while (cursor + 1 < states.size()) {
        t.step("polygon full redo to state " + std::to_string(cursor + 1));
        const bool ok = scene.redo(); t.hit("polygon.redo", ok);
        t.require(ok, "polygon.full_redo.available"); ++cursor; checkState(cursor, "full redo");
    }
    t.step("polygon redo on empty stack");
    t.check(!scene.redo() && meshExact(meshes[0], states.back()), "polygon.empty_redo.noop");
    scene.clearHistory(); // Release callbacks before their referenced mesh/camera state.
}

// Block 2: 15 geometry recipes x 5 scales x 2 Unite modes = 150 cases.
// This namespace contains independent triangle integrals and a convex half-space
// clipping oracle. It never uses the production Boolean or signed-volume helper
// to decide the reference volume.
namespace boolean_matrix {
Vec3d point(Vec3f p) { return {p.x,p.y,p.z}; }
double inner(Vec3d a,Vec3d b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3d outer(Vec3d a,Vec3d b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
double magnitude(Vec3d p) { return std::sqrt(inner(p,p)); }
std::string value(double x) { std::ostringstream s;s<<std::setprecision(17)<<x;return s.str(); }

double volume(const CanonicalMesh& m,double scale=1) {
    long double sum=0;
    for(size_t i=0;i+2<m.indices.size();i+=3) {
        const Vec3d a=point(m.positions[m.indices[i]])*(1/scale);
        const Vec3d b=point(m.positions[m.indices[i+1]])*(1/scale);
        const Vec3d c=point(m.positions[m.indices[i+2]])*(1/scale);
        sum+=static_cast<long double>(inner(a,outer(b,c)))/6;
    }
    return static_cast<double>(sum);
}
double area(const CanonicalMesh& m,double scale=1) {
    long double sum=0;
    for(size_t i=0;i+2<m.indices.size();i+=3) {
        const Vec3d a=point(m.positions[m.indices[i]])*(1/scale);
        const Vec3d b=point(m.positions[m.indices[i+1]])*(1/scale);
        const Vec3d c=point(m.positions[m.indices[i+2]])*(1/scale);
        sum+=0.5L*magnitude(outer(b-a,c-a));
    }
    return static_cast<double>(sum);
}
void near(CaseContext& t,double actual,double expected,double tolerance,const std::string& label,
          const std::string& severity="P1") {
    t.check(std::isfinite(actual)&&std::isfinite(expected)&&std::abs(actual-expected)<=tolerance,label,
            "actual="+value(actual)+" expected="+value(expected)+" tolerance="+value(tolerance),severity);
}

// A closed latitude sphere fixture with one vertex per pole and wrap-around
// indices. Avoids attributing sin(pi_float) pole seams in display primitives to
// the Boolean kernel. Outputs are never snapped, welded or repaired by tests.
CanonicalMesh sphere(float r) {
    constexpr u32 nu=16,nv=10;
    CanonicalMesh m;m.name="ClosedSphereFixture";
    m.positions.push_back({0,r,0});m.normals.push_back({0,1,0});m.uvs.push_back({0.5f,0});
    for(u32 v=1;v<nv;++v) {
        const double phi=std::numbers::pi_v<double>*double(v)/nv;
        for(u32 u=0;u<nu;++u) {
            const double th=2*std::numbers::pi_v<double>*double(u)/nu;
            const Vec3f n{float(std::sin(phi)*std::cos(th)),float(std::cos(phi)),float(std::sin(phi)*std::sin(th))};
            m.positions.push_back(n*r);m.normals.push_back(n);m.uvs.push_back({float(u)/nu,float(v)/nv});
        }
    }
    const u32 bottom=static_cast<u32>(m.positions.size());
    m.positions.push_back({0,-r,0});m.normals.push_back({0,-1,0});m.uvs.push_back({0.5f,1});
    for(u32 u=0;u<nu;++u) {
        const u32 un=(u+1)%nu;
        m.indices.insert(m.indices.end(),{0,1+un,1+u});
        for(u32 v=0;v<nv-2;++v) {
            const u32 a=1+v*nu+u,b=1+v*nu+un,c=a+nu,d=b+nu;
            m.indices.insert(m.indices.end(),{a,b,c,b,d,c});
        }
        m.indices.insert(m.indices.end(),{1+(nv-2)*nu+u,1+(nv-2)*nu+un,bottom});
    }
    m.recomputeBounds();return m;
}
CanonicalMesh transformed(const CanonicalMesh& source,const Mat4d& frame,double scale) {
    CanonicalMesh out=source;
    for(auto& p:out.positions) p=(frame.transformPoint(point(p))*scale).toFloat();
    // Normals are irrelevant to the independent integrals and topology oracle.
    out.recomputeBounds();return out;
}

struct TopologyFacts {
    size_t boundary=0,unbalanced=0,nonmanifold=0,degenerate=0,badLinks=0;
};
TopologyFacts topology(const CanonicalMesh& m) {
    TopologyFacts facts;
    std::map<std::tuple<float,float,float>,u32> ids;
    std::vector<u32> alias(m.positions.size());
    for(size_t i=0;i<m.positions.size();++i) {
        auto p=m.positions[i];auto [it,inserted]=ids.emplace(std::tuple{p.x,p.y,p.z},static_cast<u32>(ids.size()));
        (void)inserted;alias[i]=it->second;
    }
    struct Inc {size_t count=0;int balance=0;};
    std::map<std::pair<u32,u32>,Inc> edges;
    std::vector<std::vector<std::pair<u32,u32>>> links(ids.size());
    for(size_t i=0;i<m.indices.size();i+=3) {
        const std::array<u32,3> v{alias[m.indices[i]],alias[m.indices[i+1]],alias[m.indices[i+2]]};
        const Vec3d a=point(m.positions[m.indices[i]]),b=point(m.positions[m.indices[i+1]]),c=point(m.positions[m.indices[i+2]]);
        if(v[0]==v[1]||v[1]==v[2]||v[2]==v[0]||magnitude(outer(b-a,c-a))==0) ++facts.degenerate;
        for(size_t j=0;j<3;++j) {
            const auto x=v[j],y=v[(j+1)%3];auto& e=edges[std::minmax(x,y)];
            ++e.count;e.balance+=(x<y?1:-1);links[x].emplace_back(y,v[(j+2)%3]);
        }
    }
    for(const auto& [key,e]:edges) {
        (void)key;if(e.count==1)++facts.boundary;if(e.balance!=0)++facts.unbalanced;
        if(e.count!=2)++facts.nonmanifold;
    }
    for(const auto& link:links) {
        if(link.empty())continue;
        std::map<u32,std::vector<u32>> graph;
        for(auto [a,b]:link){graph[a].push_back(b);graph[b].push_back(a);}
        bool bad=false;for(const auto& [v,n]:graph){(void)v;if(n.size()!=2)bad=true;}
        std::set<u32> visited;std::vector<u32> pending{graph.begin()->first};
        while(!pending.empty()) {
            const auto v=pending.back();pending.pop_back();if(!visited.insert(v).second)continue;
            for(auto n:graph[v])pending.push_back(n);
        }
        if(bad||visited.size()!=graph.size())++facts.badLinks;
    }
    return facts;
}
void closed(CaseContext& t,const CanonicalMesh& mesh,const std::string& label,bool singularContact=false) {
    const auto f=topology(mesh);
    const std::string detail="boundary="+std::to_string(f.boundary)+" unbalanced="+std::to_string(f.unbalanced)+
        " incidenceNotTwo="+std::to_string(f.nonmanifold)+" badVertexLinks="+std::to_string(f.badLinks)+
        " degenerate="+std::to_string(f.degenerate);
    t.check(f.boundary==0,label+": no open boundary",detail);
    t.check(f.unbalanced==0,label+": balanced directed edge incidence",detail);
    t.check(f.degenerate==0,label+": nondegenerate triangles",detail);
    if(!singularContact) {
        t.check(f.nonmanifold==0,label+": exactly two incident faces per edge",detail);
        t.check(f.badLinks==0,label+": one closed cycle per vertex link",detail);
    }
}

// Independent convex reference: sequential Sutherland-Hodgman clipping of a
// polygon face list by the other operand's outward half-spaces, with planar
// angle-sorted caps. All arithmetic is double in the unit-scale fixture frame.
// This is intentionally unrelated to production triangle-pair/BVH/winding CSG.
using Polygon=std::vector<Vec3d>;
struct Plane {Vec3d n;double d;};
double convexIntersection(const CanonicalMesh& a,const CanonicalMesh& b) {
    std::vector<Polygon> faces;
    for(size_t i=0;i<a.indices.size();i+=3)
        faces.push_back({point(a.positions[a.indices[i]]),point(a.positions[a.indices[i+1]]),point(a.positions[a.indices[i+2]])});
    std::vector<Plane> planes;
    for(size_t i=0;i<b.indices.size();i+=3) {
        const Vec3d p=point(b.positions[b.indices[i]]),q=point(b.positions[b.indices[i+1]]),r=point(b.positions[b.indices[i+2]]);
        Vec3d n=outer(q-p,r-p);const double len=magnitude(n);if(len<1e-15)continue;
        n=n*(1/len);const double d=inner(n,p);
        bool duplicate=false;for(auto old:planes)
            if(magnitude(old.n-n)<1e-9&&std::abs(old.d-d)<1e-9){duplicate=true;break;}
        if(!duplicate)planes.push_back({n,d});
    }
    constexpr double eps=2e-11;
    for(const auto& plane:planes) {
        std::vector<Polygon> next;std::vector<Vec3d> cuts;
        for(const auto& face:faces) {
            Polygon clipped;
            for(size_t j=0;j<face.size();++j) {
                const Vec3d p=face[j],q=face[(j+1)%face.size()];
                const double dp=inner(plane.n,p)-plane.d,dq=inner(plane.n,q)-plane.d;
                const bool pi=dp<=eps,qi=dq<=eps;
                if(pi)clipped.push_back(p);
                if(pi!=qi) {
                    const double ratio=dp/(dp-dq);const Vec3d hit=p+(q-p)*ratio;
                    clipped.push_back(hit);cuts.push_back(hit);
                }
            }
            if(clipped.size()>=3)next.push_back(std::move(clipped));
        }
        std::vector<Vec3d> unique;
        for(auto p:cuts) {
            bool seen=false;for(auto q:unique)if(magnitude(p-q)<1e-9){seen=true;break;}
            if(!seen)unique.push_back(p);
        }
        if(unique.size()>=3) {
            Vec3d center{};for(auto p:unique)center=center+p;center=center*(1.0/unique.size());
            Vec3d u=outer(plane.n,std::abs(plane.n.x)<0.8?Vec3d{1,0,0}:Vec3d{0,1,0});u=u*(1/magnitude(u));
            const Vec3d v=outer(plane.n,u);
            std::sort(unique.begin(),unique.end(),[&](Vec3d p,Vec3d q) {
                return std::atan2(inner(p-center,v),inner(p-center,u))<std::atan2(inner(q-center,v),inner(q-center,u));
            });
            next.push_back(std::move(unique));
        }
        faces=std::move(next);if(faces.empty())return 0;
    }
    long double sum=0;
    for(const auto& face:faces)for(size_t i=1;i+1<face.size();++i)
        sum+=static_cast<long double>(inner(face[0],outer(face[i],face[i+1])))/6;
    return std::max(0.0,static_cast<double>(sum));
}

struct Recipe {
    CanonicalMesh a=primitives::makeCube(),b=primitives::makeCube();
    Mat4d fa=Mat4d::identity(),fb=Mat4d::identity();
    std::string name;
    std::optional<double> analyticIntersection;
    bool convex=true,cavity=false,singularContact=false,rectilinear=true;
    double minFeatureRadius=0.5,sharpEdgeLength=24;
};
Recipe recipe(int index,int mode) {
    Recipe r;
    const Mat4d common=Mat4d::trs({0.13,-0.17,0.09},{0.27+0.07*mode,0.39,-0.21},{1,1,1});
    switch(index) {
    case 0:r.name="identical_cube";r.analyticIntersection=1;break;
    case 1:r.name="coplanar_face_touch";r.fb=Mat4d::translation({1,0,0});r.analyticIntersection=0;break;
    case 2:r.name="edge_touch";r.fb=Mat4d::translation({1,1,0});r.analyticIntersection=0;r.singularContact=true;break;
    case 3:r.name="vertex_touch";r.fb=Mat4d::translation({1,1,1});r.analyticIntersection=0;r.singularContact=true;break;
    case 4:r.name="overlap_relative_1e-4";r.fb=Mat4d::translation({1-1e-4,0,0});r.analyticIntersection=1e-4;break;
    case 5:r.name="coplanar_partial_overlap";r.fb=Mat4d::translation({0.375,0.25,0});r.analyticIntersection=0.625*0.75;break;
    case 6:r.name="enclosed_offset_cube_cavity";r.a=primitives::makeCube(2,2,2);r.fb=Mat4d::translation({0.15,0.2,0.1});r.analyticIntersection=1;r.cavity=true;r.sharpEdgeLength=36;break;
    case 7:r.name="co_rotated_coplanar_cubes";r.fa=common;r.fb=Mat4d::mul(common,Mat4d::translation({0.6,0.2,0.15}));r.analyticIntersection=0.4*0.8*0.85;r.rectilinear=false;break;
    case 8:r.name="independently_rotated_cubes";r.fa=common;r.fb=Mat4d::trs({0.35,0.15,0.25},{-0.18,0.57+0.05*mode,0.31},{1,1,1});r.rectilinear=false;break;
    case 9:r.name="rotated_spheres";r.a=sphere(0.65f);r.b=sphere(0.5f);r.fa=common;r.fb=Mat4d::trs({0.5,0,0},{0.21,0.13,-0.37},{1,1,1});r.rectilinear=false;r.minFeatureRadius=0.5;r.sharpEdgeLength=0;break;
    case 10:r.name="crossed_rotated_cylinders";r.a=primitives::makeCylinder(0.4f,1.1f,16);r.b=primitives::makeCylinder(0.35f,1.1f,16);r.fa=common;r.fb=Mat4d::trs({0.22,0.05,0.1},{1.17,0.31,0.09},{1,1,1});r.rectilinear=false;r.minFeatureRadius=0.35;r.sharpEdgeLength=4*std::numbers::pi_v<double>*0.75;break;
    case 11:r.name="nonconvex_rotated_tori";r.a=primitives::makeTorus(0.65f,0.22f,16,8);r.b=primitives::makeTorus(0.65f,0.22f,16,8);r.fa=common;r.fb=Mat4d::trs({0.35,0.1,0},{0.19,0.31,0.65+0.05*mode},{1,1,1});r.convex=false;r.rectilinear=false;r.minFeatureRadius=0.22;r.sharpEdgeLength=0;break;
    case 12:r.name="disjoint_rotated_sphere_torus";r.a=sphere(0.5f);r.b=primitives::makeTorus(0.65f,0.2f,16,8);r.fa=common;r.fb=Mat4d::trs({2.3,0.1,0.2},{0.37,-0.21,0.19},{1,1,1});r.analyticIntersection=0;r.convex=false;r.rectilinear=false;r.minFeatureRadius=0.2;r.sharpEdgeLength=0;break;
    case 13:r.name="rotated_sphere_inside_cube_cavity";r.a=primitives::makeCube(2,2,2);r.b=sphere(0.5f);r.fa=common;r.fb=Mat4d::mul(common,Mat4d::rotationX(0.31));r.cavity=true;r.rectilinear=false;r.minFeatureRadius=0.5;r.sharpEdgeLength=24;break;
    case 14:r.name="rotated_cylinder_in_torus_hole";r.a=primitives::makeTorus(0.7f,0.18f,16,8);r.b=primitives::makeCylinder(0.2f,0.5f,16);r.fa=common;r.fb=common;r.analyticIntersection=0;r.convex=false;r.rectilinear=false;r.minFeatureRadius=0.18;r.sharpEdgeLength=4*std::numbers::pi_v<double>*0.2;break;
    default:throw std::runtime_error("Invalid Boolean recipe");
    }
    return r;
}
} // namespace boolean_matrix

void runBooleanCase(CaseContext& t,int localIndex) {
    using namespace boolean_matrix;
    constexpr std::array<double,5> scales{1e-3,0.03162277660168379,1,31.622776601683793,1e3};
    const int recipeIndex=localIndex/10,scaleIndex=(localIndex/2)%5,mode=localIndex%2;
    const double scale=scales[scaleIndex];Recipe r=recipe(recipeIndex,mode);
    const auto aCopy=r.a,bCopy=r.b;
    const auto an=transformed(r.a,r.fa,1),bn=transformed(r.b,r.fb,1);
    t.step("fixture="+r.name+" scale="+value(scale)+" unite="+(mode==0?"fast":"qef")+" resolution=24");
    t.require(checkMesh(t,r.a,"operand A")&&checkMesh(t,r.b,"operand B"),"Boolean operands structurally safe");
    const size_t inputFailures=t.failures.size();
    closed(t,r.a,"operand A");closed(t,r.b,"operand B");
    t.require(t.failures.size()==inputFailures,"Boolean fixture closure preflight");
    const double va=volume(r.a),vb=volume(r.b),sum=va+vb;
    t.require(va>0&&vb>0,"positive closed input volumes","VA="+value(va)+" VB="+value(vb));
    std::optional<double> exactI=r.analyticIntersection;
    if(r.convex) {
        const double clipped=convexIntersection(an,bn);
        if(exactI)near(t,clipped,*exactI,3e-6*sum,"independent convex oracle agrees with analytic box overlap");
        else exactI=clipped;
        if(r.cavity)near(t,clipped,vb,3e-6*sum,"inner solid is completely contained");
    }
    const Mat4d scaling=Mat4d::scale({scale,scale,scale});
    cad::BooleanInput input;input.meshA=&r.a;input.meshB=&r.b;
    input.xformA=Mat4d::mul(scaling,r.fa);input.xformB=Mat4d::mul(scaling,r.fb);
    input.baseMatA=3;input.baseMatB=7;
    std::array<double,3> volumes{};std::array<bool,3> valid{};
    std::array<CanonicalMesh,3> outputs;
    const double roundoff=32*std::numeric_limits<float>::epsilon()*sum;
    for(int op=0;op<3;++op) {
        input.op=static_cast<cad::BooleanOp>(op);
        const std::string name=cad::booleanOpLabel(input.op);
        t.step("Boolean "+name+" fixture="+r.name+" scale="+value(scale));
        const bool ok=cad::computeMeshBoolean(input,outputs[op]);t.hit("boolean."+name,ok);
        t.check(ok,"valid closed operands accepted by Boolean "+name);
        valid[op]=checkMesh(t,outputs[op],"Boolean "+name);
        if(!valid[op])continue;
        closed(t,outputs[op],"Boolean "+name,r.singularContact&&op==0);
        volumes[op]=volume(outputs[op],scale);
        const double lower=op==0?std::max(va,vb):0,upper=op==0?sum:(op==1?va:std::min(va,vb));
        t.check(std::isfinite(volumes[op])&&volumes[op]>=lower-roundoff&&volumes[op]<=upper+roundoff,
            "Boolean "+name+" respects set-volume bounds","V="+value(volumes[op])+" lower="+value(lower)+" upper="+value(upper));
        if(exactI) {
            const double expected=op==0?sum-*exactI:(op==1?va-*exactI:*exactI);
            near(t,volumes[op],expected,roundoff,"Boolean "+name+" independent volume oracle");
            t.check(expected<=roundoff||!outputs[op].indices.empty(),"nonzero Boolean result retains geometry",name+" expected="+value(expected));
            if(expected==0.0) t.check(outputs[op].indices.empty(),"regularized zero-volume Boolean result is empty",name);
        }
        t.check(meshExact(r.a,aCopy)&&meshExact(r.b,bCopy),"Boolean leaves both source meshes bit exact");
    }
    t.step("Boolean volume conservation fixture="+r.name);
    if(valid[0]&&valid[2])near(t,volumes[0]+volumes[2],sum,4*roundoff,"V(union)+V(intersection)=VA+VB");
    if(valid[1]&&valid[2])near(t,volumes[1]+volumes[2],va,4*roundoff,"V(A-B)+V(intersection)=VA");
    if(localIndex%10==0) {
        input.op=cad::BooleanOp::Union;CanonicalMesh repeated;
        const bool ok=cad::computeMeshBoolean(input,repeated);t.hit("boolean.repeat",ok);
        t.check(ok&&meshExact(outputs[0],repeated),"Boolean repeat has exact deterministic output");
    }
    t.step("Unite "+std::string(mode==0?"fast":"qef")+" fixture="+r.name+" scale="+value(scale)+" resolution=24 smoothing=0 optimize=0");
    cad::UniteParams p;p.resolution=24;p.smoothingMm=0;p.optimize=0;p.fast=mode==0;
    const std::array<cad::UniteOperand,2> operands{{{&r.a,input.xformA,3},{&r.b,input.xformB,7}}};
    CanonicalMesh united;const bool ok=cad::computeMeshUnite(operands,p,united);t.hit(mode==0?"unite.fast":"unite.qef",ok);
    t.check(ok,"valid closed operands accepted by Unite");
    if(checkMesh(t,united,"Unite")) {
        t.check(!united.indices.empty(),"Unite retains resolved material");
        closed(t,united,"Unite",r.singularContact);
        const double vu=volume(united,scale);
        Aabb3f bounds;for(auto q:an.positions)bounds.expand(q);for(auto q:bn.positions)bounds.expand(q);
        const auto ext=bounds.max-bounds.min;
        const double longest=std::max({double(ext.x),double(ext.y),double(ext.z)}),h=longest/p.resolution;
        // Explicit resolution-scaled acceptance budget for the sampled path:
        // half-cell sagitta (h^2/2r) times input area, plus half an h^2 edge strip
        // per sharp-edge metre. This is an engineering error budget, not proof
        // of a certified Hausdorff bound. Rectilinear exact output gets only
        // Float32 roundoff tolerance. Topology checks never use this tolerance.
        const double errorBudget=r.rectilinear?roundoff:
            0.5*(area(an)+area(bn))*h*h/r.minFeatureRadius+0.5*r.sharpEdgeLength*h*h+roundoff;
        const double lower=r.cavity?va-vb:std::max(va,vb),upper=r.cavity?va-vb:sum;
        t.check(std::isfinite(vu)&&vu>=lower-errorBudget&&vu<=upper+errorBudget,
            "Unite respects resolution-aware volume bounds","V="+value(vu)+" lower="+value(lower)+" upper="+value(upper)+" budget="+value(errorBudget),r.rectilinear?"P1":"P2");
        if(exactI) {
            const double expected=r.cavity?va-vb:sum-*exactI;
            near(t,vu,expected,errorBudget,"Unite independent volume oracle",r.rectilinear?"P1":"P2");
        }
        t.check(vu>0,"Unite has positive outward material volume","V="+value(vu));
    }
    t.check(meshExact(r.a,aCopy)&&meshExact(r.b,bCopy),"Unite leaves both source meshes bit exact");
}

// Block 3: deterministic, stateful spline / SplinePatch edit chains.
namespace spline_matrix {

std::string number(double v) {
    std::ostringstream s;s<<std::setprecision(17)<<v;return s.str();
}

bool finitePoint(Vec3d p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
bool samePoint(Vec3d a, Vec3d b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
double norm(Vec3d p) { return std::sqrt(p.x*p.x + p.y*p.y + p.z*p.z); }
Vec3d crossProduct(Vec3d a, Vec3d b) {
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
struct Curve {
    Vec3d p0, ha, hb, p1;
    std::string aId, bId;
};
Curve curveAt(const SplineCageData& cage, u32 si) {
    const auto& s = cage.segments.at(si);
    return {cage.vertices.at(s.a).pos, s.ha, s.hb, cage.vertices.at(s.b).pos,
            cage.vertices.at(s.a).id, cage.vertices.at(s.b).id};
}
// Independent Bernstein polynomial, evaluated in long double rather than by
// the edit kernel's repeated Float64 lerps.
Vec3d bernstein(const Curve& c, double parameter) {
    const long double t=parameter, u=1-t;
    const auto axis = [&](double a, double ha, double hb, double b) {
        return static_cast<double>(u*u*u*a + 3*u*u*t*(static_cast<long double>(a)+ha)
             + 3*u*t*t*(static_cast<long double>(b)+hb) + t*t*t*b);
    };
    return {axis(c.p0.x,c.ha.x,c.hb.x,c.p1.x),
            axis(c.p0.y,c.ha.y,c.hb.y,c.p1.y),
            axis(c.p0.z,c.ha.z,c.hb.z,c.p1.z)};
}
double curveTolerance(const Curve& c) {
    return 2e-10 * std::max({1.0,norm(c.p0),norm(c.p1),norm(c.ha),norm(c.hb)});
}
u32 longestSegment(const SplineCageData& cage, unsigned offset=0) {
    std::vector<std::pair<double,u32>> ranked;
    for (u32 si=0;si<cage.segments.size();++si) {
        const auto& s=cage.segments[si];
        if (s.a<cage.vertices.size() && s.b<cage.vertices.size())
            ranked.emplace_back(norm(cage.vertices[s.b].pos-cage.vertices[s.a].pos),si);
    }
    std::sort(ranked.begin(),ranked.end(),[](auto a,auto b) {
        return a.first!=b.first ? a.first>b.first : a.second<b.second;
    });
    if (ranked.empty()) return kInvalidU32;
    return ranked[offset % std::min<size_t>(ranked.size(),4)].second;
}
u32 findVertex(const SplineCageData& cage, const std::string& id) {
    for (u32 vi=0;vi<cage.vertices.size();++vi) if (cage.vertices[vi].id==id) return vi;
    return kInvalidU32;
}
u32 degreeTwoCorner(const SplineCageData& cage, unsigned offset) {
    std::vector<u32> candidates;
    for (u32 vi=0;vi<cage.vertices.size();++vi) {
        std::vector<u32> neighbors;
        for (const auto& s:cage.segments) {
            if(s.a==vi) neighbors.push_back(s.b);
            else if(s.b==vi) neighbors.push_back(s.a);
        }
        if(neighbors.size()!=2) continue;
        const Vec3d a=cage.vertices[neighbors[0]].pos-cage.vertices[vi].pos;
        const Vec3d b=cage.vertices[neighbors[1]].pos-cage.vertices[vi].pos;
        const double na=norm(a),nb=norm(b);
        if(na<=1e-5 || nb<=1e-5) continue;
        const double cosine=(a.x*b.x+a.y*b.y+a.z*b.z)/(na*nb);
        if(cosine>-0.98 && cosine<0.98) candidates.push_back(vi);
    }
    return candidates.empty()?kInvalidU32:candidates[offset%candidates.size()];
}
bool sameCells(const std::vector<SplineCell>& a,const std::vector<SplineCell>& b) {
    if(a.size()!=b.size()) return false;
    for(size_t ci=0;ci<a.size();++ci) {
        if(a[ci].loops.size()!=b[ci].loops.size()) return false;
        for(size_t li=0;li<a[ci].loops.size();++li) {
            const auto& x=a[ci].loops[li];const auto& y=b[ci].loops[li];
            if(x.size()!=y.size()) return false;
            for(size_t ei=0;ei<x.size();++ei)
                if(x[ei].edge!=y[ei].edge || x[ei].reversed!=y[ei].reversed) return false;
        }
    }
    return true;
}
void checkCells(CaseContext& t,const SplineCageData& cage,
                const std::vector<SplineCell>& cells,const std::string& label) {
    size_t empty=0,shortLoops=0,broken=0;
    for(size_t ci=0;ci<cells.size();++ci) {
        const auto& cell=cells[ci];
        empty+=cell.loops.empty();
        for(const auto& loop:cell.loops) {
            shortLoops+=loop.size()<2;
            for(size_t ei=0;ei<loop.size();++ei) {
                const auto& e=loop[ei];const auto& next=loop[(ei+1)%loop.size()];
                t.require(e.edge<cage.segments.size() && next.edge<cage.segments.size(),
                          label+".edge_reference", "cell="+std::to_string(ci));
                const auto& a=cage.segments[e.edge];const auto& b=cage.segments[next.edge];
                broken+=(e.reversed?a.a:a.b)!=(next.reversed?b.b:b.a);
            }
        }
    }
    t.check(empty==0 && shortLoops==0,label+".nonempty_loops",
            "emptyCells="+std::to_string(empty)+" shortLoops="+std::to_string(shortLoops));
    t.check(broken==0,label+".oriented_loop_closure","brokenJunctions="+std::to_string(broken));
}
void validate(CaseContext& t,const SplineCageData& cage,unsigned variant) {
    bool points=true,handles=true,angles=std::isfinite(cage.approxAngle),ids=true;
    std::set<std::string> vids,sids;
    for(const auto& v:cage.vertices) {
        points &= finitePoint(v.pos);
        ids &= !v.id.empty() && vids.insert(v.id).second;
    }
    for(const auto& s:cage.segments) {
        t.require(s.a<cage.vertices.size() && s.b<cage.vertices.size(),
                  "spline.segment_endpoints", "segment="+s.id+" a="+std::to_string(s.a)+
                  " b="+std::to_string(s.b)+" vertices="+std::to_string(cage.vertices.size()));
        handles &= finitePoint(s.ha) && finitePoint(s.hb);
        angles &= !s.approxAngle || std::isfinite(*s.approxAngle);
        ids &= !s.id.empty() && sids.insert(s.id).second;
    }
    t.require(points && handles && angles,"spline.finite_controls");
    t.check(ids,"spline.unique_control_ids");
    size_t disconnected=0,unclosed=0;
    for(const auto& seq:cage.sequences) {
        t.require(seq.first==kInvalidU32 || seq.first<cage.vertices.size(),
                  "spline.sequence_first_reference","sequence="+seq.id);
        for(u32 si:seq.segments)
            t.require(si<cage.segments.size(),"spline.sequence_segment_reference","sequence="+seq.id);
        if(seq.segments.empty()) continue;
        u32 current=seq.first;
        if(current==kInvalidU32) current=cage.segments[seq.segments.front()].a;
        const u32 first=current;
        bool connected=true;
        for(u32 si:seq.segments) {
            const auto& s=cage.segments[si];
            if(s.a==current) current=s.b;
            else if(s.b==current) current=s.a;
            else {connected=false;break;}
        }
        disconnected+=!connected;
        unclosed+=seq.closed && (!connected || current!=first);
    }
    t.check(disconnected==0,"spline.sequence_continuity","brokenSequences="+std::to_string(disconnected));
    t.check(unclosed==0,"spline.closed_sequence_closure","unclosedSequences="+std::to_string(unclosed));
    for(const auto& h:cage.freeHandles) {
        t.require(h.vertex<cage.vertices.size(),"spline.free_handle_reference");
        t.check(finitePoint(h.in)&&finitePoint(h.out),"spline.finite_free_handles");
    }
    checkCells(t,cage,cage.sourceCells,"spline.source_cells");
    const auto cells=resolveSplineCells(cage),again=resolveSplineCells(cage);
    t.hit("spline.resolveSplineCells");
    t.check(sameCells(cells,again),"spline.cell_resolution_repeatability");
    checkCells(t,cage,cells,"spline.resolved_cells");
    for(SplinePatchMode mode:{SplinePatchMode::Cad,SplinePatchMode::Organic}) {
        SplinePatchOptions opts;
        opts.mode=mode;opts.subdiv=4+(variant%3);opts.autoLod=false;
        opts.fastSurface=true;opts.lodScale=1.0f;
        CanonicalMesh a,b;std::string ea,eb;
        const bool okA=evaluateSplinePatch(cage,opts,a,&ea);
        const bool okB=evaluateSplinePatch(cage,opts,b,&eb);
        const std::string name=mode==SplinePatchMode::Cad?"CAD":"Organic";
        t.hit("spline.evaluateSplinePatch."+name,okA);
        t.hit("spline.evaluateSplinePatch."+name,okB);
        t.check(okA==okB && ea==eb,"spline.evaluation_status_repeatability."+name,ea+" | "+eb);
        if(cells.empty()) {
            t.check(!okA && !ea.empty() && a.indices.empty(),"spline.empty_surface_contract."+name,ea);
            continue;
        }
        t.check(okA,"spline.nonempty_surface."+name,"cells="+std::to_string(cells.size())+" error="+ea);
        if(!okA) continue;
        if(!checkMesh(t,a,"spline.surface."+name)) continue;
        t.check(meshExact(a,b),"spline.surface_repeatability."+name,
                "first="+std::to_string(meshFingerprint(a))+" second="+std::to_string(meshFingerprint(b)));
        bool idsValid=a.triCellIds.size()==a.indices.size()/3;
        for(u32 ci:a.triCellIds) idsValid &= ci<cells.size();
        t.check(idsValid,"spline.triangle_cell_mapping."+name,
                "triangles="+std::to_string(a.indices.size()/3)+" cellIds="+std::to_string(a.triCellIds.size()));
    }
}
SplineCageData fixture(int variant,double scale) {
    SplineCageData cage;
    switch(variant) {
    case 0:case 1:cage=spline_edit::makeSquareSpline(2.0*scale,1.5*scale,0,2);break;
    case 2:case 3:cage=spline_edit::makeCircleSpline(scale,2);break;
    case 4:{
        parametric::ParamSplineDesc pentagon;
        pentagon.shape=SplineShapeType::Polyhedron;
        pentagon.diameter=2*scale;
        pentagon.faces=5;
        if(!parametric::generateParamSpline(pentagon,cage))return {};
        break;
    }
    case 5:cage=makeTestCurvedCubeCage(static_cast<float>(scale),0.18f);break;
    case 6:cage=spline_edit::makeSplineWithHole(1.2*scale,0.45*scale,2);break;
    default:cage=spline_edit::makeArcSpline(scale,0,220,2);break;
    }
    if(variant==0 || variant==2 || variant==4) {
        SplineCell cell;cell.loops.emplace_back();
        for(u32 si:cage.sequences.front().segments) cell.loops.front().push_back({si,false});
        cage.sourceCells.push_back(std::move(cell));
    }
    if(variant==6) {
        // Authored annular cell: a filled outer loop and a clockwise inner
        // loop, rather than two independent filled contours.
        SplineCell cell;cell.loops.resize(2);
        for(u32 si:cage.sequences[0].segments) cell.loops[0].push_back({si,false});
        for(auto it=cage.sequences[1].segments.rbegin();it!=cage.sequences[1].segments.rend();++it) {
            cell.loops[1].push_back({*it,true});
            cage.segments[*it].hasBoundary=true;cage.segments[*it].boundary=true;
        }
        cage.sourceCells.push_back(std::move(cell));
    }
    return cage;
}

} // namespace spline_matrix

void runSplineCase(CaseContext& t,int localIndex) {
    using namespace spline_matrix;
    const int variant=localIndex%8;
    const double scale=0.7+0.07*(localIndex/8);
    SplineCageData cage=fixture(variant,scale);
    auto lineCut=[&](Vec3d a,Vec3d b,Vec3d view,u32 only=kInvalidU32){
        spline_line_cut::Options options;
        options.unitsPerMm=0.001;
        options.projection.eyeZ=32;
        options.projection.pixels=1000;
        if(view.y!=0) options.projection.frame=std::to_array(Mat4d::rotationX(kPiD/2).m);
        for(auto p:{a,b}) {
            const auto projected=spline_line_cut::projectPoint(options.projection,p);
            options.line.push_back({projected.x,projected.y});
        }
        if(only!=kInvalidU32){
            options.hasSegmentsFilter=true;
            options.segments={cage.segments.at(only).id};
        }
        spline_line_cut::Result cut;
        std::string error;
        const bool ok=spline_line_cut::execute(cage,std::move(options),cut,&error);
        t.require(ok,"spline.line_cut_execute",error);
        if(cut.changed)cage=std::move(cut.data);
        return static_cast<u32>(cut.vertices.size());
    };
    const unsigned operations=20+static_cast<unsigned>(localIndex%6);
    std::string pendingDelete;
    Curve pendingCurve{};bool hasPendingCurve=false;
    t.step("spline seed variant="+std::to_string(variant)+" scale="+number(scale)+
           " requestedEdits="+std::to_string(operations));
    validate(t,cage,static_cast<unsigned>(localIndex));

    for(unsigned op=0;op<operations;++op) {
        t.require(!cage.segments.empty(),"spline.chain_has_editable_segment");
        const u32 si=longestSegment(cage,static_cast<unsigned>(localIndex)+op/9);
        t.require(si<cage.segments.size(),"spline.selected_segment_reference");
        const unsigned kind=op==0?9:(op-1)%9;
        if(kind==9 && (variant<=4 || variant==6)) {
            const size_t oldSegments=cage.segments.size();
            const auto oldCells=resolveSplineCells(cage);
            const double y=0.113*scale;
            t.step("spline.lineCut unrestricted A=(-3s,0.113s,0) B=(3s,0.113s,0) view=(0,0,1) s="+
                   number(scale)+" oldCells="+std::to_string(oldCells.size()));
            const u32 hits=lineCut({-3*scale,y,0},{3*scale,y,0},{0,0,1});
            t.hit("spline.lineCut",hits>0);
            t.check(hits==(variant==6?4u:2u),"spline.seed_cut_intersection_count","hits="+std::to_string(hits));
            const auto after=resolveSplineCells(cage);
            if(variant!=6 && hits==2 && oldCells.size()==1)
                t.check(after.size()==2,"spline.line_cut_partitions_surface_cell",
                        "beforeCells=1 afterCells="+std::to_string(after.size())+" intersections=2");
            if(variant==6 && hits==4) {
                size_t crossesHole=0;
                // The four de Casteljau pieces are appended before the new
                // straight joins. A join midpoint strictly inside the known
                // circular hole cannot belong to either filled region.
                for(size_t i=oldSegments+hits;i<cage.segments.size();++i) {
                    const auto& s=cage.segments[i];
                    const Vec3d p=(cage.vertices[s.a].pos+cage.vertices[s.b].pos)*0.5;
                    if(std::hypot(p.x,p.y)<0.7*0.45*scale) ++crossesHole;
                }
                t.check(crossesHole==0,"spline.line_cut_preserves_hole",
                        "joinsInsideHole="+std::to_string(crossesHole));
            }
        } else if(kind==0 || kind==9) {
            const Curve old=curveAt(cage,si);
            const u32 oldSegments=static_cast<u32>(cage.segments.size());
            const double split=0.23+0.07*((localIndex+static_cast<int>(op))%7);
            t.step("spline.subdivide segment="+std::to_string(si)+" t="+number(split));
            const u32 inserted=spline_edit::subdivideSegmentAt(cage,si,split);
            t.hit("spline.subdivide",inserted!=kInvalidU32);
            t.require(inserted<cage.vertices.size() && oldSegments<cage.segments.size(),"spline.subdivide_result");
            const Curve left=curveAt(cage,si),right=curveAt(cage,oldSegments);
            double maxError=0;
            for(unsigned k=0;k<=16;++k) {
                const double u=double(k)/16;
                const Vec3d p=u<=split?bernstein(left,u/split):bernstein(right,(u-split)/(1-split));
                maxError=std::max(maxError,norm(p-bernstein(old,u)));
            }
            t.check(maxError<=curveTolerance(old),"spline.de_casteljau_shape_preservation",
                    "maxError="+number(maxError));
        } else if(kind==1) {
            const u32 vi=degreeTwoCorner(cage,static_cast<unsigned>(localIndex)+op);
            t.step("spline.bevel vertex="+std::to_string(vi)+" radius="+number(0.06*scale));
            const size_t beforeV=cage.vertices.size(),beforeS=cage.segments.size();
            const u32 count=spline_edit::bevelSplineVertices(cage,std::array<u32,1>{vi},0.06*scale);
            t.hit("spline.bevel",count>0);
            if(vi!=kInvalidU32) {
                t.check(count==1,"spline.bevel_degree_two_accepted");
                t.check(cage.vertices.size()==beforeV+1 && cage.segments.size()==beforeS+1,
                        "spline.bevel_control_count");
            } else {
                t.check(cage.vertices.size()==beforeV && cage.segments.size()==beforeS,
                        "spline.inapplicable_bevel_no_mutation");
            }
        } else if(kind==2) {
            const u32 vi=cage.segments[si].a;
            std::vector<Vec3d> before;for(const auto& v:cage.vertices) before.push_back(v.pos);
            t.step("spline.toggleSmooth vertex="+std::to_string(vi));
            const bool changed=spline_edit::toggleVertexSmooth(cage,vi);
            t.hit("spline.toggleSmooth",changed);
            bool stable=before.size()==cage.vertices.size();
            for(size_t i=0;i<before.size() && i<cage.vertices.size();++i) stable &= samePoint(before[i],cage.vertices[i].pos);
            t.check(stable,"spline.toggle_smooth_keeps_positions");
        } else if(kind==3) {
            const bool connect=((localIndex+static_cast<int>(op/9))%2)==0;
            const size_t oldCells=cage.sourceCells.size(),oldVertices=cage.vertices.size();
            std::vector<Vec3d> before;for(const auto& v:cage.vertices) before.push_back(v.pos);
            const double distance=(localIndex%2?-1:1)*0.035*scale;
            t.step("spline.outline segment="+std::to_string(si)+" distance="+number(distance)+
                   " connectRings="+std::to_string(connect));
            const auto result=spline_edit::outlineSplineSelection(cage,std::array<u32,1>{si},distance,connect);
            t.hit("spline.outline",!result.empty());
            t.check(result.size()==1 && cage.vertices.size()==oldVertices+2,"spline.outline_result");
            t.check(cage.sourceCells.size()==oldCells+(connect?1:0),"spline.outline_cell_count");
            bool unchanged=true;for(size_t i=0;i<before.size();++i) unchanged &= samePoint(before[i],cage.vertices[i].pos);
            t.check(unchanged,"spline.outline_keeps_original_controls");
        } else if(kind==4) {
            const Curve old=curveAt(cage,si);
            Vec3d delta=crossProduct(old.p1-old.p0,{0,0,1});
            if(norm(delta)<1e-8) delta=crossProduct(old.p1-old.p0,{0,1,0});
            delta=delta*(0.11*scale/std::max(norm(delta),1e-8))+Vec3d{0,0,0.07*scale};
            t.step("spline.extrude segment="+std::to_string(si)+" delta=("+number(delta.x)+","+
                   number(delta.y)+","+number(delta.z)+")");
            const size_t cellsBefore=cage.sourceCells.size();
            const auto frontier=spline_edit::extrudeSplineSegments(cage,std::array<u32,1>{si},delta);
            t.hit("spline.extrude",!frontier.empty());
            t.require(frontier.size()==1 && frontier[0]<cage.segments.size(),"spline.extrude_frontier");
            t.check(cage.sourceCells.size()==cellsBefore+1,"spline.extrude_cell_count");
            const Curve next=curveAt(cage,frontier[0]);double maxError=0;
            for(unsigned k=0;k<=8;++k)
                maxError=std::max(maxError,norm(bernstein(next,double(k)/8)-bernstein(old,double(k)/8)-delta));
            t.check(maxError<=curveTolerance(old),"spline.extrude_exact_curve_translation",
                    "maxError="+number(maxError));
        } else if(kind==5) {
            pendingCurve=curveAt(cage,si);hasPendingCurve=false;pendingDelete.clear();
            const Vec3d mid=bernstein(pendingCurve,0.413);
            Vec3d tangent=bernstein(pendingCurve,0.414)-bernstein(pendingCurve,0.412);
            Vec3d view{0,0,1};Vec3d cut=crossProduct(view,tangent);
            if(norm(cut)<1e-9) {view={0,1,0};cut=crossProduct(view,tangent);}
            cut=cut*(3*scale/std::max(norm(cut),1e-9));
            t.step("spline.lineCut restricted segment="+std::to_string(si)+" through t=0.413 view=("+
                   number(view.x)+","+number(view.y)+","+number(view.z)+")");
            const size_t before=cage.vertices.size();
            const u32 hits=lineCut(mid-cut,mid+cut,view,si);
            t.hit("spline.lineCut",hits>0);
            // A projected cubic can cross the same cut more than once.
            // Require the intended contact and verify every split independently.
            const double tol=curveTolerance(pendingCurve);
            bool intended=false, onLine=true;
            for(size_t j=before;j<cage.vertices.size();++j) {
                const Vec3d d=cage.vertices[j].pos-mid;
                intended|=norm(d)<=tol;
                onLine&=std::abs(dot(d,crossProduct(view,cut)))<=tol*norm(cut);
            }
            t.check(hits>=1 && hits<=3 && cage.vertices.size()==before+hits && onLine && intended,
                    "spline.restricted_cut_intersections","hits="+std::to_string(hits));
            if(hits==1 && cage.vertices.size()==before+1) {
                pendingDelete=cage.vertices.back().id;hasPendingCurve=true;
            }
        } else if(kind==6) {
            u32 vi=findVertex(cage,pendingDelete);
            if(vi==kInvalidU32) vi=degreeTwoCorner(cage,static_cast<unsigned>(localIndex));
            if(vi==kInvalidU32) vi=cage.segments[si].a;
            t.step("spline.delete vertex="+std::to_string(vi)+" dissolveDegree2=true");
            spline_edit::SplineSelection selection;selection.vertices={vi};
            const u32 removed=spline_edit::deleteSplineSelection(cage,selection,true);
            t.hit("spline.delete.vertex",removed>0);
            t.check(selection.empty(),"spline.delete_clears_selection");
            if(hasPendingCurve && vi!=kInvalidU32) {
                u32 restored=kInvalidU32;bool reverse=false;
                for(u32 j=0;j<cage.segments.size();++j) {
                    const auto& s=cage.segments[j];
                    const auto& a=cage.vertices[s.a].id;const auto& b=cage.vertices[s.b].id;
                    if(a==pendingCurve.aId && b==pendingCurve.bId) {restored=j;break;}
                    if(a==pendingCurve.bId && b==pendingCurve.aId) {restored=j;reverse=true;break;}
                }
                t.check(restored!=kInvalidU32,"spline.dissolve_restores_original_span");
                if(restored!=kInvalidU32) {
                    const Curve next=curveAt(cage,restored);double maxError=0;
                    for(unsigned k=0;k<=16;++k) {
                        const double u=double(k)/16;
                        maxError=std::max(maxError,norm(bernstein(next,reverse?1-u:u)-bernstein(pendingCurve,u)));
                    }
                    t.check(maxError<=curveTolerance(pendingCurve),"spline.dissolve_inverts_split_geometry",
                            "maxError="+number(maxError));
                }
            }
            hasPendingCurve=false;pendingDelete.clear();
        } else if(kind==7) {
            const size_t oldV=cage.vertices.size(),oldS=cage.segments.size();
            t.step("spline.weld duplicated segment="+std::to_string(si)+" endpoints onto stationary controls tolerance="+
                   number(1e-7*scale));
            spline_edit::SplineSelection selection;selection.segments={si};
            const u32 copied=spline_edit::duplicateSplineSelection(cage,selection);
            t.hit("spline.duplicate_for_weld",copied>0);
            t.require(copied==1 && selection.segments.size()==1,"spline.weld_fixture_duplicate");
            const auto duplicate=cage.segments[selection.segments[0]];
            const std::string first=cage.vertices[duplicate.a].id,second=cage.vertices[duplicate.b].id;
            for(const auto& id:{first,second}) {
                const u32 moved=findVertex(cage,id);
                t.require(moved<cage.vertices.size(),"spline.weld_duplicate_vertex_present");
                const Vec3d stationary=cage.vertices[moved].pos;
                const u32 result=spline_edit::autoWeldSplineVertex(cage,moved,1e-7*scale);
                t.hit("spline.weld",result!=kInvalidU32);
                t.require(result<cage.vertices.size(),"spline.weld_result");
                t.check(samePoint(cage.vertices[result].pos,stationary),"spline.weld_retains_stationary_position");
            }
            t.check(cage.vertices.size()==oldV && cage.segments.size()==oldS,
                    "spline.weld_removes_duplicate_span",
                    "beforeV="+std::to_string(oldV)+" afterV="+std::to_string(cage.vertices.size())+
                    " beforeS="+std::to_string(oldS)+" afterS="+std::to_string(cage.segments.size()));
        } else {
            const u32 chosen=static_cast<u32>((localIndex+op)%cage.segments.size());
            t.step("spline.delete segment="+std::to_string(chosen)+" dissolveDegree2=false");
            spline_edit::SplineSelection selection;selection.segments={chosen};
            const u32 removed=spline_edit::deleteSplineSelection(cage,selection,false);
            t.hit("spline.delete.segment",removed>0);
            t.check(removed>0,"spline.delete_existing_segment");
        }
        validate(t,cage,static_cast<unsigned>(localIndex)+op);
    }
}

// SCENE_MATRIX_FRAGMENT
namespace scene_matrix {
struct Row {
    std::string name, parent;
    Mat4d local{}, pivot{};
    std::vector<u8> attributes, geometry;
};
using State = std::map<std::string, Row>;

bool matrixExact(const Mat4d& a, const Mat4d& b) {
    for (size_t i = 0; i < 16; ++i)
        if (std::bit_cast<u64>(a.m[i]) != std::bit_cast<u64>(b.m[i])) return false;
    return true;
}
double matrixError(const Mat4d& a, const Mat4d& b) {
    double e = 0;
    for (size_t i = 0; i < 16; ++i) e = std::max(e, std::abs(a.m[i]-b.m[i]));
    return e;
}
bool matrixNear(const Mat4d& a, const Mat4d& b) {
    if (!finiteMatrix(a) || !finiteMatrix(b)) return false;
    double scale = 1;
    for (size_t i = 0; i < 16; ++i) scale = std::max({scale, std::abs(a.m[i]), std::abs(b.m[i])});
    return matrixError(a,b) <= 2e-11*scale;
}
std::string number(double n) { std::ostringstream s; s << std::setprecision(17) << n; return s.str(); }
Guid128 guidOf(const SceneStore& s, EntityId id) {
    return s.isAlive(id) ? s.guids()[s.toDense(id)] : Guid128{};
}
State capture(const SceneStore& s, const std::vector<CanonicalMesh>& meshes) {
    State result;
    for (EntityId id : s.entityIds()) {
        // Read SoA columns directly: snapshotEntity() is used by production
        // History and Clipboard, and must not also define our reference state.
        const u32 i = s.toDense(id), parent = s.parentSlots()[i];
        Row row;
        row.name = s.names()[i]; row.parent = (parent == kInvalidU32 ? Guid128{} : s.guids()[parent]).toHex();
        row.local = s.localTransforms()[i]; row.pivot = s.localPivots()[i];
        ExactBytes b;
        b.put(s.names()[i]); b.put(static_cast<u8>(s.kinds()[i])); b.put(s.meshIndices()[i]); b.put(s.materialIds()[i]);
        b.put(s.localSpheres()[i]); b.put(s.colors()[i]); b.put(s.roughness()[i]); b.put(s.metallic()[i]); b.put(s.matTypes()[i]);
        b.put(static_cast<u8>(s.flags()[i] & ~(kEntitySelected | kEntityHovered))); b.put(s.siblingOrderOf(id));
        row.attributes = std::move(b.data);
        if (s.meshIndices()[i] < meshes.size()) row.geometry = meshBytes(meshes[s.meshIndices()[i]]);
        result.emplace(s.guids()[i].toHex(), std::move(row));
    }
    return result;
}
bool stateExact(const State& a, const State& b) {
    if (a.size() != b.size()) return false;
    for (const auto& [g,r] : a) {
        auto it = b.find(g);
        if (it == b.end()) return false;
        const auto& q = it->second;
        if (r.parent != q.parent || !matrixExact(r.local,q.local) || !matrixExact(r.pivot,q.pivot) ||
            r.attributes != q.attributes || r.geometry != q.geometry) return false;
    }
    return true;
}
void compare(CaseContext& t, const State& actual, const State& expected, const std::string& phase) {
    t.check(actual.size() == expected.size(), "scene.history.entity_count", phase);
    // Native-created GUID values contain entropy. Check their relationships,
    // while ordering diagnostics by stable fixture data, not GUID hash order.
    std::vector<const State::value_type*> ordered;
    for (const auto& item : expected) ordered.push_back(&item);
    std::sort(ordered.begin(),ordered.end(),[](auto a,auto b) {
        const auto& x=a->second; const auto& y=b->second;
        if(x.name!=y.name) return x.name<y.name;
        if(x.attributes!=y.attributes) return x.attributes<y.attributes;
        for(size_t i=0;i<16;++i) {
            const u64 xb=std::bit_cast<u64>(x.local.m[i]),yb=std::bit_cast<u64>(y.local.m[i]);
            if(xb!=yb) return xb<yb;
        }
        return x.geometry<y.geometry;
    });
    for (const auto* item : ordered) {
        const auto& [g,want] = *item;
        const auto it = actual.find(g);
        if (!t.check(it != actual.end(), "scene.history.guid_restored", phase+" "+want.name)) continue;
        const auto& got = it->second;
        const std::string detail = phase+" "+want.name;
        t.check(got.parent == want.parent, "scene.history.parent_exact", detail);
        t.check(matrixExact(got.local,want.local), "scene.history.local_bits", detail+" max_error="+number(matrixError(got.local,want.local)),
                matrixNear(got.local,want.local) ? "P2" : "P1");
        t.check(matrixExact(got.pivot,want.pivot), "scene.history.pivot_bits", detail);
        t.check(got.attributes == want.attributes, "scene.history.attributes_exact", detail);
        t.check(got.geometry == want.geometry, "scene.history.mesh_exact", detail);
    }
}

Mat4d fixtureAffine(unsigned n) {
    // Dyadic translations and shear plus non-unit scales/reflections exercise
    // full affine restoration without an Euler decomposition in the oracle.
    Mat4d m = Mat4d::identity();
    m.m[0] = n%3 == 1 ? -1.25 : 1.125;
    m.m[5] = 0.875; m.m[10] = 1.25;
    m.m[4] = 0.0625*(1+n%3); m.m[8] = -0.03125; m.m[9] = 0.125;
    m.m[12] = 0.375*n; m.m[13] = -0.25*n; m.m[14] = 0.125*n;
    return m;
}
Mat4d independentMultiply(const Mat4d& a, const Mat4d& b) {
    Mat4d r{};
    for (size_t c = 0; c < 4; ++c) for (size_t row = 0; row < 4; ++row) {
        long double v = 0;
        for (size_t k = 0; k < 4; ++k) v += static_cast<long double>(a.m[k*4+row])*b.m[c*4+k];
        r.m[c*4+row] = static_cast<double>(v);
    }
    return r;
}

void validate(CaseContext& t, SceneStore& s, JobSystem& jobs,
              const std::vector<CanonicalMesh>& meshes, std::vector<EntityId>& previous,
              std::set<u32>& dead) {
    for (EntityId id : previous) if (!s.isAlive(id)) dead.insert(id.raw);
    previous = s.entityIds();
    const size_t n = s.count();
    bool sizes = s.entityIds().size() == n && s.guids().size() == n && s.kinds().size() == n &&
        s.localTransforms().size() == n && s.worldTransforms().size() == n && s.localPivots().size() == n &&
        s.parentSlots().size() == n && s.depths().size() == n && s.flags().size() == n && s.names().size() == n &&
        s.meshIndices().size() == n && s.localSpheres().size() == n && s.materialIds().size() == n &&
        s.colors().size() == n && s.roughness().size() == n && s.metallic().size() == n && s.matTypes().size() == n;
    t.require(sizes, "scene.soa.column_lengths");
    std::set<u32> handles, sparse;
    std::set<std::string> guids;
    bool maps = true, parents = true, acyclic = true;
    for (u32 slot = 0; slot < n; ++slot) {
        const auto id = s.entityIds()[slot];
        maps &= s.isAlive(id) && s.toDense(id) == slot && handles.insert(id.raw).second && sparse.insert(id.index()).second;
        maps &= s.guids()[slot].isValid() && guids.insert(s.guids()[slot].toHex()).second && s.findByGuid(s.guids()[slot]) == id;
        const u32 p = s.parentSlots()[slot];
        parents &= p == kInvalidU32 || (p < n && p != slot);
        if (p < n) parents &= s.parentOf(id) == s.entityIds()[p];
        else parents &= !s.parentOf(id).isValid();
        std::set<u32> path;
        u32 cur = slot;
        while (cur != kInvalidU32) {
            if (cur >= n || !path.insert(cur).second) { acyclic = false; break; }
            cur = s.parentSlots()[cur];
        }
    }
    t.require(maps, "scene.dense_sparse.guid_bijection");
    t.require(parents, "scene.parentSlots.valid");
    t.require(acyclic, "scene.hierarchy.acyclic");
    bool stale = true;
    for (u32 raw : dead) stale &= !s.isAlive(EntityId{raw}) && s.toDense(EntityId{raw}) == kInvalidU32;
    t.check(stale, "scene.handles.stale_rejected");

    // Acyclicity is checked BEFORE calling production hierarchy traversal.
    s.evaluateHierarchy(jobs);
    u32 selected = 0;
    std::set<u32> selectionFromFlags;
    bool children = true, depths = true, world = true, finite = true;
    for (u32 slot = 0; slot < n; ++slot) {
        const EntityId id = s.entityIds()[slot];
        if (s.flags()[slot] & kEntitySelected) { ++selected; selectionFromFlags.insert(id.raw); }
        std::set<u32> wantChildren, gotChildren;
        for (u32 child = 0; child < n; ++child) if (s.parentSlots()[child] == slot) wantChildren.insert(s.entityIds()[child].raw);
        for (EntityId child : s.childrenOf(id)) children &= gotChildren.insert(child.raw).second;
        children &= wantChildren == gotChildren;
        u32 depth = 0, cur = s.parentSlots()[slot];
        Mat4d composed = s.localTransforms()[slot];
        while (cur != kInvalidU32) { ++depth; composed = independentMultiply(s.localTransforms()[cur],composed); cur = s.parentSlots()[cur]; }
        depths &= s.depths()[slot] == depth;
        finite &= finiteMatrix(s.localTransforms()[slot]) && finiteMatrix(s.localPivots()[slot]) && finiteMatrix(s.worldTransforms()[slot]);
        world &= matrixNear(s.worldTransforms()[slot],composed);
        if (s.meshIndices()[slot] != kInvalidU32) t.require(s.meshIndices()[slot] < meshes.size(), "scene.mesh_slot.valid");
    }
    std::set<u32> selectedApi;
    for (EntityId id : s.selectedEntities()) {
        t.check(s.isAlive(id) && selectedApi.insert(id.raw).second, "scene.selection.live_unique");
    }
    t.check(selected == s.selectedCount() && selectedApi == selectionFromFlags, "scene.selectedCount.exact");
    const EntityId primary = s.selectedEntity();
    t.check(!primary.isValid() || (s.isAlive(primary) && selectionFromFlags.contains(primary.raw)), "scene.selection.primary_valid");
    t.check(children, "scene.parent_child.reciprocal");
    t.check(depths, "scene.depths.exact");
    t.check(finite, "scene.affine.finite");
    t.check(world, "scene.world_equals_parent_times_local");
    t.check(s.historyBytes() <= 256ull*1024*1024, "scene.history.bounded");
}

struct TreeRow {
    std::string parent;
    Mat4d local{}, world{}, pivot{};
    u32 mesh = kInvalidU32;
    std::vector<u8> geometry;
};
using Tree = std::map<std::string, TreeRow>;
Tree captureTree(const SceneStore& s, const std::vector<CanonicalMesh>& meshes, EntityId root) {
    Tree tree;
    for (EntityId id : s.subtreeOf(root)) {
        const u32 i = s.toDense(id);
        TreeRow r;
        const auto p = s.parentOf(id);
        if (id != root && s.isAlive(p)) r.parent = s.names()[s.toDense(p)];
        r.local = s.localTransforms()[i]; r.world = s.worldTransforms()[i]; r.pivot = s.localPivots()[i]; r.mesh = s.meshIndices()[i];
        if (r.mesh < meshes.size()) r.geometry = meshBytes(meshes[r.mesh]);
        tree.emplace(s.names()[i], std::move(r));
    }
    return tree;
}
void compareTree(CaseContext& t, const Tree& actual, const Tree& source, bool paste) {
    t.check(actual.size() == source.size(), "scene.copy.subtree_size");
    for (const auto& [name,want] : source) {
        const auto it = actual.find(name);
        if (!t.check(it != actual.end(), "scene.copy.names_preserved", name)) continue;
        const auto& got = it->second;
        t.check(got.parent == want.parent, "scene.copy.parent_remap", name);
        const Mat4d expectedLocal = paste && want.parent.empty() ? want.world : want.local;
        t.check(matrixExact(got.local,expectedLocal), "scene.copy.local_exact", name);
        t.check(matrixNear(got.world,want.world), "scene.copy.world_preserved", name);
        t.check(matrixExact(got.pivot,want.pivot), "scene.copy.pivot_exact", name);
        t.check(got.geometry == want.geometry, "scene.copy.geometry_frozen", name);
        if (want.mesh != kInvalidU32) t.check(got.mesh != want.mesh, "scene.copy.independent_mesh_slot", name);
    }
}

struct Transition { State before, after; std::string label; };
} // namespace scene_matrix

void runSceneCase(CaseContext& t) {
    using namespace scene_matrix;
    JobSystem jobs(2);
    std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f,0.75f,0.5f)};
    SceneStore s;
    s.setCanonicalMeshesRef(&meshes);
    s.setCloneMeshCallback([&](u32 source) {
        if (source >= meshes.size()) return kInvalidU32;
        const auto copy = meshes[source];
        meshes.push_back(copy);
        return static_cast<u32>(meshes.size()-1);
    });
    SceneClipboard clipboard;
    std::array<Guid128,5> baselineGuids{};
    for (u32 i = 0; i < 5; ++i) {
        EntityCreateDesc d;
        d.guid = Guid128::fromSeed(0x5733470000ull+i);
        d.name = "baseline."+std::to_string(i);
        d.kind = i >= 3 ? EntityKind::Mesh : EntityKind::Group;
        d.meshIndex = i >= 3 ? 0u : kInvalidU32;
        d.localSphere = meshes[0].sphere;
        if (i > 0 && i < 4) d.parent = s.findByGuid(baselineGuids[i-1]);
        d.local = fixtureAffine(i+1);
        d.pivot = Mat4d::translation({0.125*i,-0.0625*i,0.03125*i});
        const EntityId id = s.createEntity(d);
        baselineGuids[i] = guidOf(s,id);
    }
    s.clearHistory();
    std::vector<EntityId> previous;
    std::set<u32> dead;
    const auto validateNow = [&] { validate(t,s,jobs,meshes,previous,dead); };
    t.step("scene baseline: five entities, four levels, dyadic shears/reflections/custom pivots, empty history");
    validateNow();
    const State initial = capture(s,meshes);
    std::vector<Transition> applied, undone;

    const auto edit = [&](const std::string& name, const std::function<bool()>& fn) {
        const State before = capture(s,meshes);
        const u32 depth = s.undoDepth(), redo = s.redoDepth();
        const bool ok = fn();
        t.hit("scene."+name,ok);
        validateNow();
        const State after = capture(s,meshes);
        if (s.undoDepth() == depth+1) {
            t.check(s.redoDepth() == 0, "scene.new_edit.clears_redo", name);
            applied.push_back({before,after,name}); undone.clear();
        } else {
            t.check(s.undoDepth() == depth && s.redoDepth() == redo, "scene.edit.history_delta", name);
            t.check(stateExact(after,before), "scene.edit.unrecorded_mutation", name);
        }
        t.check(!ok || s.undoDepth() == depth+1, "scene.edit.one_history", name);
        return ok;
    };
    const auto undoOne = [&](const std::string& phase) {
        t.require(!applied.empty(), "scene.model.undo_available", phase);
        Transition tx = std::move(applied.back()); applied.pop_back();
        const bool ok = s.undo(); t.hit("scene.undo",ok);
        t.require(ok, "scene.undo.available",phase);
        validateNow(); compare(t,capture(s,meshes),tx.before,phase+" "+tx.label);
        undone.push_back(std::move(tx));
        t.check(s.undoDepth() == applied.size() && s.redoDepth() == undone.size(), "scene.history.model_depth",phase);
    };
    const auto redoOne = [&](const std::string& phase) {
        t.require(!undone.empty(), "scene.model.redo_available",phase);
        Transition tx = std::move(undone.back()); undone.pop_back();
        const bool ok = s.redo(); t.hit("scene.redo",ok);
        t.require(ok, "scene.redo.available",phase);
        validateNow(); compare(t,capture(s,meshes),tx.after,phase+" "+tx.label);
        applied.push_back(std::move(tx));
        t.check(s.undoDepth() == applied.size() && s.redoDepth() == undone.size(), "scene.history.model_depth",phase);
    };
    Guid128 ownerGuid{}, childAGuid{}, childBGuid{}, groupedGuid{}, pastedGuid{};
    EntityId lastDeleted = EntityId::invalid();
    Tree frozen;
    size_t userOperations = 0;
    for (int step = 0; step < 300; ++step) {
        const int cycle = step/20, op = step%20;
        const std::string prefix = "scene user_step="+std::to_string(step+1)+" cycle="+std::to_string(cycle)+" ";
        auto owner = [&] { return s.findByGuid(ownerGuid); };
        auto a = [&] { return s.findByGuid(childAGuid); };
        auto b = [&] { return s.findByGuid(childBGuid); };
        const EntityId baselineParent = s.findByGuid(baselineGuids[cycle%3]);
        ++userOperations;
        switch (op) {
        case 0: case 1: case 2: case 19: {
            t.step(prefix+(op == 19 ? "create branch after undo; discard redo" : "create group/mesh with explicit GUID"));
            EntityCreateDesc d;
            d.guid = Guid128::fromSeed(0x5733471000ull+static_cast<u64>(step));
            d.name = "c"+std::to_string(cycle)+".node"+std::to_string(op);
            d.kind = op == 0 ? EntityKind::Group : EntityKind::Mesh;
            d.parent = op == 0 || op == 19 ? baselineParent : op == 1 ? owner() : a();
            d.local = fixtureAffine(static_cast<unsigned>(cycle+op+1));
            d.pivot = Mat4d::translation({0.25,-0.125,0.0625});
            if (d.kind == EntityKind::Mesh) {
                meshes.push_back(primitives::makeCube(0.5f+0.03125f*cycle,0.75f,0.625f));
                d.meshIndex = static_cast<u32>(meshes.size()-1); d.localSphere = meshes.back().sphere;
            }
            EntityId made{};
            t.require(edit("create",[&] { made = s.createEntityWithUndo(d); return s.isAlive(made); }), "scene.create.accepted");
            if (op == 0) ownerGuid = guidOf(s,made);
            if (op == 1) childAGuid = guidOf(s,made);
            if (op == 2) childBGuid = guidOf(s,made);
            if (op == 19) t.check(s.redoDepth() == 0, "scene.branch.redo_cleared");
            break;
        }
        case 3: {
            t.step(prefix+"reparent B from A to group; preserve full world affine");
            const auto beforeWorld = s.worldTransforms()[s.toDense(b())];
            t.require(edit("reparent",[&] { return s.reparentEntity(b(),owner(),true,true); }), "scene.reparent.accepted");
            t.check(s.parentOf(b()) == owner() && matrixNear(s.worldTransforms()[s.toDense(b())],beforeWorld), "scene.reparent.world_and_parent");
            break;
        }
        case 4: {
            t.step(prefix+"reject group-to-child cycle and self-parent; preserve history and scene");
            const State before = capture(s,meshes);
            const u32 depth = s.undoDepth(), redo = s.redoDepth();
            const bool cycleRejected = !s.reparentEntity(owner(),a(),true,true);
            const bool selfRejected = !s.reparentEntity(a(),a(),true,true);
            t.hit("scene.reject_cycle",cycleRejected&&selfRejected);
            t.check(cycleRejected&&selfRejected, "scene.cycles.rejected");
            t.check(stateExact(before,capture(s,meshes)) && depth == s.undoDepth() && redo == s.redoDepth(), "scene.cycles.atomic");
            break;
        }
        case 5: {
            t.step(prefix+"select A,B,A; selection counts unique live handles");
            const u32 depth = s.undoDepth();
            const std::array ids{a(),b(),a()}; s.setSelection(ids); t.hit("scene.select");
            t.check(s.selectedCount() == 2, "scene.selection.deduplicated");
            t.check(s.undoDepth() == depth, "scene.selection.transient");
            break;
        }
        case 6: {
            t.step(prefix+"group selected A,B preserving world frames");
            const auto wa = s.worldTransforms()[s.toDense(a())], wb = s.worldTransforms()[s.toDense(b())];
            EntityId g{};
            t.require(edit("group",[&] { g = s.groupSelected("c"+std::to_string(cycle)+".wrapper"); return s.isAlive(g); }), "scene.group.accepted");
            groupedGuid = guidOf(s,g);
            t.check(s.parentOf(a()) == g && s.parentOf(b()) == g, "scene.group.membership");
            t.check(matrixNear(wa,s.worldTransforms()[s.toDense(a())]) && matrixNear(wb,s.worldTransforms()[s.toDense(b())]), "scene.group.world_preserved");
            break;
        }
        case 7: {
            t.step(prefix+"ungroup wrapper preserving children and their world frames");
            const auto wa = s.worldTransforms()[s.toDense(a())], wb = s.worldTransforms()[s.toDense(b())];
            s.selectSingle(s.findByGuid(groupedGuid));
            t.require(edit("ungroup",[&] { return s.ungroupSelected() == 1; }), "scene.ungroup.accepted");
            t.check(s.parentOf(a()) == owner() && s.parentOf(b()) == owner(), "scene.ungroup.membership");
            t.check(matrixNear(wa,s.worldTransforms()[s.toDense(a())]) && matrixNear(wb,s.worldTransforms()[s.toDense(b())]), "scene.ungroup.world_preserved");
            break;
        }
        case 8: {
            t.step(prefix+"duplicate group subtree with independent mesh slots");
            const Tree source = captureTree(s,meshes,owner());
            std::vector<EntityId> copies;
            t.require(edit("duplicate",[&] { const std::array ids{owner()}; copies = s.duplicateEntities(ids); return copies.size() == 1; }), "scene.duplicate.accepted");
            compareTree(t,captureTree(s,meshes,copies[0]),source,false);
            break;
        }
        case 9: {
            t.step(prefix+"copy original subtree, freezing geometry and world frame");
            s.selectSingle(owner()); frozen = captureTree(s,meshes,owner());
            const State before = capture(s,meshes); const u32 depth = s.undoDepth();
            const bool ok = clipboard.copySelected(s); t.hit("scene.copy",ok);
            t.require(ok, "scene.clipboard.copy_accepted");
            t.check(clipboard.count() == frozen.size() && !clipboard.empty(), "scene.clipboard.count");
            t.check(stateExact(before,capture(s,meshes)) && s.undoDepth() == depth, "scene.clipboard.copy_nonmutating");
            break;
        }
        case 10: {
            t.step(prefix+"edit copied source frame and geometry in one real HistoryCustomOp transaction");
            const EntityId src = owner(), meshOwner = a();
            const Guid128 g = guidOf(s,src), mg = guidOf(s,meshOwner);
            const u32 mi = s.meshIndices()[s.toDense(meshOwner)];
            const Mat4d beforeLocal = s.localTransforms()[s.toDense(src)];
            Mat4d afterLocal = beforeLocal; afterLocal.m[12] += 0.375;
            const CanonicalMesh beforeMesh = meshes[mi];
            CanonicalMesh afterMesh = beforeMesh;
            for (auto& p : afterMesh.positions) p.y += 0.1875f;
            afterMesh.recomputeBounds();
            edit("source_edit",[&] {
                const auto apply = [&s,&meshes,g,mg,mi](const Mat4d& local,const CanonicalMesh& m) {
                    s.setLocalTransform(s.findByGuid(g),local); meshes[mi] = m;
                    const auto mid = s.findByGuid(mg); if (s.isAlive(mid)) s.setMeshIndex(mid,mi,m.sphere);
                };
                apply(afterLocal,afterMesh);
                HistoryCustomOp h;
                h.approxBytes = meshBytes(beforeMesh).size()+meshBytes(afterMesh).size()+sizeof(Mat4d)*2;
                h.undoFn = [apply,beforeLocal,beforeMesh] { apply(beforeLocal,beforeMesh); };
                h.redoFn = [apply,afterLocal,afterMesh] { apply(afterLocal,afterMesh); };
                HistoryEntry entry; entry.label = "Source geometry and frame"; entry.ops.push_back(std::move(h)); s.commitHistory(std::move(entry));
                return true;
            });
            t.require(checkMesh(t,meshes[mi],"edited clipboard source"), "scene.source_mesh.safe");
            break;
        }
        case 11: {
            t.step(prefix+"paste frozen subtree after changing source");
            std::vector<EntityId> roots;
            t.require(edit("paste",[&] { roots = clipboard.paste(s); return roots.size() == 1; }), "scene.paste.accepted");
            pastedGuid = guidOf(s,roots[0]);
            t.check(!s.parentOf(roots[0]).isValid(), "scene.paste.root_world_frame");
            compareTree(t,captureTree(s,meshes,roots[0]),frozen,true);
            break;
        }
        case 12: {
            const bool subtree = cycle%2 != 0;
            t.step(prefix+"destroy original "+(subtree ? "subtree" : "parent; detach children at preserved world frames"));
            const auto wa = s.worldTransforms()[s.toDense(a())], wb = s.worldTransforms()[s.toDense(b())];
            lastDeleted = owner();
            t.require(edit("destroy",[&] { const std::array ids{lastDeleted}; return s.deleteEntitiesWithUndo(ids,subtree); }), "scene.destroy.accepted");
            t.check(!s.isAlive(lastDeleted), "scene.destroy.stale_handle");
            if (!subtree) {
                t.check(!s.parentOf(a()).isValid() && !s.parentOf(b()).isValid(), "scene.destroy.children_detached");
                t.check(matrixNear(wa,s.worldTransforms()[s.toDense(a())]) && matrixNear(wb,s.worldTransforms()[s.toDense(b())]), "scene.destroy.children_world");
            } else t.check(!s.isAlive(a()) && !s.isAlive(b()), "scene.destroy.subtree_removed");
            break;
        }
        case 13: t.step(prefix+"undo destruction; compare independent before snapshot"); undoOne("interleaved undo"); break;
        case 14: t.step(prefix+"redo destruction; compare independent after snapshot"); redoOne("interleaved redo"); break;
        case 15: {
            t.step(prefix+"isolate pasted subtree without modifying authored visibility or history");
            const State before = capture(s,meshes); const u32 depth = s.undoDepth();
            const EntityId root = s.findByGuid(pastedGuid);
            const std::array ids{root}; const bool ok = s.setIsolated(ids); t.hit("scene.isolate",ok);
            t.check(ok && stateExact(before,capture(s,meshes)) && s.undoDepth() == depth, "scene.isolate.transient");
            const auto members = s.subtreeOf(root); std::set<u32> included;
            for (EntityId id : members) included.insert(id.raw);
            bool effective = true;
            for (u32 slot = 0; slot < s.count(); ++slot) effective &= s.isSlotVisibleEffective(slot) ==
                (included.contains(s.entityIds()[slot].raw) && (s.flags()[slot]&kEntityVisible));
            t.check(effective, "scene.isolate.effective_visibility");
            break;
        }
        case 16: {
            t.step(prefix+"select live baseline and duplicate/stale/invalid handles");
            const EntityId live = s.findByGuid(baselineGuids[4]);
            const std::array ids{live,lastDeleted,live,EntityId::invalid()};
            s.setSelection(ids); t.hit("scene.select");
            t.check(s.selectedCount() == 1 && s.selectedEntity() == live, "scene.selection.reject_stale");
            break;
        }
        case 17: {
            t.step(prefix+"leave isolate without a history entry");
            const State before = capture(s,meshes); const u32 depth = s.undoDepth();
            s.clearIsolate(); t.hit("scene.isolate_clear");
            t.check(!s.isIsolated() && stateExact(before,capture(s,meshes)) && s.undoDepth() == depth, "scene.isolate_clear.transient");
            break;
        }
        case 18: t.step(prefix+"undo destruction again before a new branch"); undoOne("branch undo"); break;
        }
        validateNow();
        t.require(s.count() < 512 && applied.size() < 512, "scene.fixture.resource_bound");
    }
    t.check(userOperations == 300, "scene.chain.length_300");
    const State final = capture(s,meshes);
    while (!applied.empty()) { t.step("scene full undo remaining="+std::to_string(applied.size())); undoOne("full undo"); }
    t.step("scene compare complete authored scene to the nonempty initial checkpoint");
    compare(t,capture(s,meshes),initial,"full undo initial");
    t.check(!s.undo(), "scene.empty_undo.noop");
    while (!undone.empty()) { t.step("scene full redo remaining="+std::to_string(undone.size())); redoOne("full redo"); }
    compare(t,capture(s,meshes),final,"full redo final");
    t.check(!s.redo(), "scene.empty_redo.noop");
    // Leave the executable's final state at the original authored scene as well.
    while (!applied.empty()) { t.step("scene final undo remaining="+std::to_string(applied.size())); undoOne("final undo"); }
    compare(t,capture(s,meshes),initial,"final initial");
    t.check(!s.isIsolated(), "scene.final.isolate_cleared");
    t.check(clipboard.count() == frozen.size(), "scene.history.clipboard_survives");
    // Selection, isolate, clipboard contents and retired pool slots are explicitly
    // transient. They are validated independently, never rewritten to make the
    // authored scene comparison pass. All live mesh bytes are part of State.
}

std::string caseBlock(int id) {
    return id <= 200 ? "polygon" : id <= 350 ? "boolean_unite" : id <= 550 ? "spline_patch" : "scene_history";
}

void printCaseJson(const CaseContext& t, bool aborted, double seconds) {
    std::cout << "[CASE_JSON] {\"case\":" << t.caseId << ",\"block\":" << jsonString(caseBlock(t.caseId))
              << ",\"checks\":" << t.checks << ",\"failed_checks\":" << t.failures.size()
              << ",\"aborted\":" << (aborted ? "true" : "false") << ",\"seconds\":" << seconds << ",\"failures\":[";
    for (size_t i = 0; i < t.failures.size(); ++i) {
        if (i) std::cout << ',';
        const auto& f = t.failures[i];
        std::cout << "{\"step\":" << f.step << ",\"priority\":" << jsonString(f.severity)
                  << ",\"invariant\":" << jsonString(f.invariant) << ",\"detail\":" << jsonString(f.detail) << '}';
    }
    std::cout << "],\"coverage\":{";
    bool first = true;
    for (const auto& [name, n] : t.coverage) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << jsonString(name) << ":{\"attempted\":" << n.attempted << ",\"effective\":" << n.effective << '}';
    }
    std::cout << "},\"trace\":[";
    for (size_t i = 0; i < t.trace.size(); ++i) {
        if (i) std::cout << ',';
        std::cout << jsonString(t.trace[i]);
    }
    std::cout << "]}\n";
}
} // namespace pro_w3g

int main(int argc, char** argv) {
    using namespace pro_w3g;
    int selected = 0, block = 0;
    bool list = false, verbose = false, failFast = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::cout << "CAD invariant matrix: 551 independently initialized deterministic cases.\n"
                         "  --case=N    exactly one case, 1..551\n"
                         "  --block=N   1 polygon (1..200), 2 Boolean/Unite (201..350),\n"
                         "              3 Spline/Patch (351..550), 4 Scene/History (551)\n"
                         "  --list      list selected cases without executing\n"
                         "  --verbose   print every step and failed check\n"
                         "  --fail-fast stop after first failing case (never a pass)\n"
                         "Every run emits CASE_JSON and SUMMARY_JSON, with complete operation traces.\n";
            return 0;
        }
        if (arg == "--list") list = true;
        else if (arg == "--verbose") verbose = true;
        else if (arg == "--fail-fast") failFast = true;
        else if (arg.starts_with("--case=") || arg.starts_with("--block=")) {
            const bool isCase = arg.starts_with("--case=");
            const auto n = arg.substr(isCase ? 7 : 8);
            int parsed = 0;
            auto [end, error] = std::from_chars(n.data(), n.data()+n.size(), parsed);
            if (error != std::errc{} || end != n.data()+n.size() || parsed < 1 || parsed > (isCase ? 551 : 4) ||
                (isCase ? selected != 0 : block != 0)) {
                std::cerr << "Invalid or repeated argument: " << arg << '\n'; return 2;
            }
            (isCase ? selected : block) = parsed;
        } else { std::cerr << "Unknown argument: " << arg << '\n'; return 2; }
    }
    if (selected && block) { std::cerr << "Use either --case or --block, not both.\n"; return 2; }
    std::cout << std::unitbuf << std::setprecision(17);
    u64 totalChecks = 0, totalFailures = 0, failedCases = 0, abortedCases = 0, executed = 0;
    std::map<std::string, Coverage> coverage;
    std::array<u64, 4> blockCases{}, blockFailures{};
    const auto suiteStart = std::chrono::steady_clock::now();
    for (int id = 1; id <= 551; ++id) {
        const int b = id <= 200 ? 1 : id <= 350 ? 2 : id <= 550 ? 3 : 4;
        if ((selected && id != selected) || (block && b != block)) continue;
        if (list) { std::cout << id << ' ' << caseBlock(id) << '\n'; continue; }
        CaseContext t; t.caseId = id; t.verbose = verbose;
        bool aborted = false;
        const auto start = std::chrono::steady_clock::now();
        std::cout << "[RUN] case=" << id << " block=" << caseBlock(id) << '\n';
        try {
            if (b == 1) runPolygonCase(t, id-1);
            else if (b == 2) runBooleanCase(t, id-201);
            else if (b == 3) runSplineCase(t, id-351);
            else runSceneCase(t);
        } catch (const CaseAbort&) { aborted = true; }
        catch (const std::exception& e) { t.check(false, "runner.exception", e.what()); aborted = true; }
        catch (...) { t.check(false, "runner.exception", "non-standard exception"); aborted = true; }
        t.check(t.checks != 0, "runner.nonempty_case");
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        printCaseJson(t, aborted, seconds);
        ++executed; ++blockCases[b-1];
        if (!t.failures.empty()) { ++failedCases; ++blockFailures[b-1]; }
        abortedCases += aborted ? 1u : 0u;
        totalChecks += t.checks; totalFailures += t.failures.size();
        for (const auto& [op,n] : t.coverage) { coverage[op].attempted += n.attempted; coverage[op].effective += n.effective; }
        if (failFast && !t.failures.empty()) break;
    }
    if (list) return 0;
    // A block cannot become green by executing every command as a no-op or by
    // silently losing one operation family. Single-case runs remain isolated.
    const std::array<std::vector<std::string>,4> required{{
        {"polygon.addPoint","polygon.lineCut","polygon.extrude.face","polygon.extrude.edge","polygon.bridge","polygon.closeHole",
         "polygon.delete.vertex","polygon.delete.edge","polygon.delete.face","polygon.subdivide","polygon.taubinSmooth","polygon.slice",
         "polygon.qem","polygon.isotropicRemesh","polygon.recomputeCreaseNormals","polygon.undo","polygon.redo"},
        {"boolean.Union","boolean.Subtract","boolean.Intersect","unite.fast","unite.qef"},
        {"spline.lineCut","spline.bevel","spline.outline","spline.subdivide","spline.extrude","spline.delete.vertex","spline.delete.segment",
         "spline.weld","spline.toggleSmooth","spline.resolveSplineCells","spline.evaluateSplinePatch.CAD","spline.evaluateSplinePatch.Organic"},
        {"scene.create","scene.destroy","scene.reparent","scene.reject_cycle","scene.group","scene.ungroup","scene.duplicate",
         "scene.copy","scene.paste","scene.isolate","scene.select","scene.undo","scene.redo"}
    }};
    const std::array<u64,4> blockSizes{200,150,200,1};
    u64 coverageChecks=0,coverageFailures=0;
    for(size_t b=0;b<4;++b) if(blockCases[b]==blockSizes[b]) for(const auto& op:required[b]) {
        ++coverageChecks;
        const auto it=coverage.find(op);
        if(it==coverage.end() || it->second.effective==0) {
            ++coverageFailures;
            std::cout << "[COVERAGE_FAIL] No effective application of " << op << '\n';
        }
    }
    totalChecks+=coverageChecks; totalFailures+=coverageFailures;
    std::cout << "[SUMMARY_JSON] {\"scope\":\"portable_cpu_only\",\"cases\":" << executed
              << ",\"passed_cases\":" << executed-failedCases << ",\"failed_cases\":" << failedCases
              << ",\"aborted_cases\":" << abortedCases << ",\"checks\":" << totalChecks << ",\"failed_checks\":" << totalFailures
              << ",\"coverage_checks\":" << coverageChecks << ",\"coverage_failures\":" << coverageFailures
              << ",\"seconds\":" << std::chrono::duration<double>(std::chrono::steady_clock::now()-suiteStart).count() << ",\"blocks\":[";
    for (int b = 0; b < 4; ++b) {
        if (b) std::cout << ',';
        std::cout << "{\"block\":" << b+1 << ",\"cases\":" << blockCases[b] << ",\"failed_cases\":" << blockFailures[b] << '}';
    }
    std::cout << "],\"coverage\":{";
    bool first = true;
    for (const auto& [op,n] : coverage) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << jsonString(op) << ":{\"attempted\":" << n.attempted << ",\"effective\":" << n.effective << '}';
    }
    std::cout << "}}\n";
    return totalFailures ? 1 : 0;
}
