#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace frame::spline_authoring {

// Exact base-36 ID generator matching index.html `j(e, t) = t + (e.next++).toString(36)`.
std::string nextBase36Id(u32& nextId, char prefix);

struct SplitSpan {
    Vec3d point{}, leftA{}, leftB{}, rightA{}, rightB{};
    f64 t = 0.5;
};

// The authored endpoints and their local handle vectors use the same unit.
bool splitSpan(Vec3d a, Vec3d ha, Vec3d hb, Vec3d b, f64 t, f64 unitsPerMm,
               bool hasMotionFrames, SplitSpan& out);

// Synchronize the cage's ID counter once before a batch. Returns the new
// vertex index. The right half is appended, retaining the original left ID.
u32 splitSegment(SplineCageData& cage, u32 segIdx, f64 t, f64 unitsPerMm, bool hasMotionFrames = false);

// Exact de Casteljau inverse for two adjacent cubics (orders 1..3, 128*eps*scale tolerance).
bool unsplitCubic(const std::array<Vec3d, 4>& left,
                  const std::array<Vec3d, 4>& right,
                  std::array<Vec3d, 4>& out);

struct DeleteElementsInput {
    std::vector<std::string> vertices;
    std::vector<std::string> segments;
    bool dissolveDegree2 = true;
};

struct DeleteElementsResult {
    std::vector<std::string> vertices;
    std::vector<std::string> segments;
};

DeleteElementsResult deleteSplineElements(SplineCageData& cage, const DeleteElementsInput& input);

// Welds `sourceId` onto `targetId` (preserving stationary target position, splitting curved
// self-lobes at t=0.5, merging identical/straight duplicate spans, migrating freeHandles,
// repairing sequences & cleaning orphans). Returns `targetId`.
std::string weldSplineVertices(SplineCageData& cage,
                               const std::string& targetId,
                               const std::string& sourceId,
                               bool hasMotionFrames = false,
                               f64 unitsPerMm = 1.0);

struct SoftAnchor {
    std::string segmentId;
    bool isStart = true; // true = "a", false = "b"
};

// Transport unselected tangent handles with the edited direction and length.
struct TangentCarry {
    Vec3d axis{};
    f64 cosine = 1.0, sine = 0.0, scale = 1.0;
    TangentCarry(Vec3d before, Vec3d after, f64 unitsPerMm);
    Vec3d apply(Vec3d handle) const;
};

enum class TangentMode { Hard, Soft, Equal };

// Hard and Equal need only the selected handle ends. Collect connected
// ends before free ends. All references remain valid until finish().
class TangentStar {
    bool incoming_ = false, outgoing_ = false;
    std::vector<Vec3d*> handles_;
public:
    bool add(Vec3d& handle, bool outgoing, bool connected, TangentMode mode, f64 epsilon);
    bool finish(f64 epsilon);
};

// One edit per selected vertex. The native cage uses metres, SSF1 uses millimetres.
bool editTangents(SplineCageData& cage, std::span<const u32> vertices, TangentMode mode,
                  f64 unitsPerMm, const SoftAnchor* anchor = nullptr);
bool editTangentsById(SplineCageData& cage, const std::vector<std::string>& vertexIds,
                      TangentMode mode, const SoftAnchor* anchor = nullptr);

// Existing cage callers use the millimetre authoring contract.
bool setSplineSoft(SplineCageData& cage,
                   const std::vector<std::string>& vertexIds,
                   bool soft = true,
                   const SoftAnchor* anchor = nullptr);

// One row per copied edge, in selection order. Input [endpoint slot A, B]
// uses compact local slots < 2 * edge count. Output is in path order:
// [source slot | reversed, seed slot | closed]. A branched component keeps
// each span separate. Invalid input is rejected before writing any rows.
inline constexpr u32 kCopyFlag = 1u << 31;
bool planSplineCopies(std::span<u32> rows);

struct SetSequenceResult {
    bool ok = false;
    std::string reason;
    std::string sequence;
    std::vector<std::string> segments;
    bool closed = false;
};

SetSequenceResult setSegmentsAsSequence(SplineCageData& cage,
                                        const std::vector<std::string>& segmentIds);

struct TopologyPlane {
    Vec3d origin{};
    Vec3d normal{};
    Vec3d u{};
    Vec3d v{};
    f64 maxError = 0.0;
    f64 tolerance = 0.0;
    bool planar = false;
};

struct TopologyEdgeRef {
    std::string id;
    std::string from;
    std::string to;
    bool reversed = false;
};

struct TopologyComponent {
    std::vector<std::string> vertices;
    std::vector<std::string> edges;
};

struct TopologyContour {
    std::string id;
    std::vector<std::string> vertices;
    std::vector<TopologyEdgeRef> edges;
    bool hasPlane = false;
    TopologyPlane plane{};
    bool planar = false;
};

struct TopologyPatchCell {
    std::string id;
    std::vector<std::string> vertices;
    std::vector<TopologyEdgeRef> edges;
    std::vector<std::vector<TopologyEdgeRef>> loops;
    bool planar = false;
    bool hasPlane = false;
    TopologyPlane plane{};
};

struct SplineTopologyResult {
    std::vector<TopologyComponent> components;
    std::vector<TopologyContour> contours;
    std::vector<TopologyPatchCell> patchCells;
    std::vector<std::string> warnings;
};

SplineTopologyResult resolveSplineTopology(const SplineCageData& cage);

struct RawValidationVertex {
    std::string id;
    bool validFinite = true;
    Vec3d pos{};
};

struct RawValidationFreeHandle {
    std::string vertexId;
    bool valid = true;
};

struct RawValidationSegment {
    std::string id;
    std::string a;
    std::string b;
    bool validHandles = true;
    Vec3d ha{};
    Vec3d hb{};
    bool soft = false;
    bool hasApproxAngle = false;
    f64 approxAngle = 0.0;
};

struct RawValidationSequence {
    std::string id;
    bool closed = false;
    bool hasFirst = false;
    std::string first;
    std::vector<std::string> segments;
};

struct RawValidationCage {
    f64 approxAngle = 10.0;
    std::vector<RawValidationVertex> vertices;
    std::vector<RawValidationFreeHandle> freeHandles;
    std::vector<RawValidationSegment> segments;
    std::vector<RawValidationSequence> sequences;
};

struct SplineValidationResult {
    bool ok = false;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
    u32 vertices = 0u;
    u32 segments = 0u;
    u32 sequences = 0u;
    u32 approximationPoints = 0u;
};

SplineValidationResult validateSplineRaw(const RawValidationCage& raw);
SplineValidationResult validateSpline(const SplineCageData& cage);

} // namespace frame::spline_authoring
