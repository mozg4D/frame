#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace frame::spline_authoring {

// Exact base-36 ID generator matching index.html `j(e, t) = t + (e.next++).toString(36)`.
std::string nextBase36Id(u32& nextId, char prefix);

// The same Float64 de Casteljau construction serves edits and generated profiles.
inline auto cubicSplitAt(const std::array<Vec3d, 4>& p, f64 t) {
    const auto mix = [t](Vec3d a, Vec3d b) { return a + (b - a) * t; };
    const auto a = mix(p[0], p[1]), b = mix(p[1], p[2]), c = mix(p[2], p[3]);
    const auto d = mix(a, b), e = mix(b, c), mid = mix(d, e);
    return std::pair{std::array{p[0], a, d, mid}, std::array{mid, e, c, p[3]}};
}

// A direct edit needs only one span, its position in the sequence and
// locally addressed endpoints. A new midpoint can only touch its two halves.
struct SplitSite {
    u32 position = 0, first = kInvalidU32;
    u32 previousA = kInvalidU32, previousB = kInvalidU32;
    u32 connect = kInvalidU32;
};

struct ControlLink {
    u32 a = kInvalidU32, b = kInvalidU32;
    void observe(u32 x, u32 y);
    bool pending() const { return a != b && a != kInvalidU32 && b != kInvalidU32; }
};

// Bind the inner endpoint of each half. The other endpoint and all
// authored flags remain on the caller's original and copied segment.
struct SplitHalf {
    u32& join;
    Vec3d& ha;
    Vec3d& hb;
};

struct ControlInsert {
    enum Slot : u32 { Vertex, Tail, Sequence, Bridge, SlotCount };
    u32 next = 0, position = 0;
    std::array<u32, SlotCount> keys{kInvalidU32, kInvalidU32, kInvalidU32, kInvalidU32};
    ControlLink link;
    Vec3d point{};
    f64 t = 0.5;

    // The original left segment keeps its identity and optional properties.
    // Validate the complete edit, including a possible link, before writing.
    bool split(SplitHalf left, SplitHalf right, Vec3d start, Vec3d end, u32 mid,
               SplitSite site, f64 parameter, f64 unitsPerMm, bool hasMotionFrames);
    u32 append(SplineCageData& cage, u32 segment, f64 parameter, f64 unitsPerMm,
               bool hasMotionFrames, SplitSite site = {});
    bool reserveKeys();
    bool retryKey(u32 slot);
    static u32 insertion(u32 at, bool reverse) { return reverse ? at : at + 1; }
};

void appendConnection(SplineCageData& cage, ControlLink link, u32 sequence, u32 segment);

// Synchronize the cage's ID counter once before a batch. Returns the new
// vertex index. The right half is appended, retaining the original left ID.
u32 splitSegment(SplineCageData& cage, u32 segIdx, f64 t, f64 unitsPerMm,
                 bool hasMotionFrames = false, u32 connect = kInvalidU32);

// Exact de Casteljau inverse for two adjacent cubics (orders 1..3, 128*eps*scale tolerance).
bool unsplitCubic(const std::array<Vec3d, 4>& left,
                  const std::array<Vec3d, 4>& right,
                  std::array<Vec3d, 4>& out);

struct HandleTarget {
    u32 index = kInvalidU32;
    u8  kind  = 0; // 0=seg.ha, 1=seg.hb, 2=free.in, 3=free.out
};

struct DeleteElementsInput {
    std::span<const u32> vertices;
    std::span<const u32> segments;
    bool dissolveDegree2 = true;
    std::span<const HandleTarget> zeroHandles{};
};

struct DeleteElementsResult {
    std::vector<std::string> vertices;
    std::vector<std::string> segments;
    u32 zeroed = 0;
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

// Relative handles follow their selected vertex as vectors. A handle moved
// independently follows the displayed tip, leaving its anchor fixed.
struct ControlTransform {
    const Mat4d& delta;
    f64 handleScale;
    Vec3d point(Vec3d p) const { return delta.transformPoint(p); }
    Vec3d vector(Vec3d h) const { return delta.transformVector(h); }
    Vec3d handle(Vec3d anchor, Vec3d h) const {
        // Evaluate the displacement directly so a tiny handle survives even
        // when the origin is too distant to represent anchor + h exactly.
        Mat4d motion = delta;
        motion.m[0] -= 1.0;
        motion.m[5] -= 1.0;
        motion.m[10] -= 1.0;
        const Vec3d d = motion.transformPoint(anchor);
        return vector(h) + Vec3d{d.x / handleScale, d.y / handleScale, d.z / handleScale};
    }
};

// Transport unselected tangent handles with the edited direction and length.
struct TangentCarry {
    Vec3d axis{};
    f64 cosine = 1.0, sine = 0.0, scale = 1.0;
    TangentCarry(Vec3d before, Vec3d after, f64 unitsPerMm);
    Vec3d apply(Vec3d handle) const;
};

enum class TangentMode : u8 { Soft = 0, Hard = 1, Equal = 2 };

// Hard and Equal need only the selected handle ends. Collect connected
// ends before free ends. All references remain valid until finish().
class TangentStar {
    bool incoming_ = false, outgoing_ = false;
    std::vector<Vec3d*> handles_;
public:
    // Hard writes a segment flag even when the handle was already zero.
    bool add(Vec3d& handle, bool outgoing, bool connected, bool& hard, TangentMode mode, f64 epsilon);
    bool finish(f64 epsilon);
};

// The native cage uses metres, the browser uses millimetres.
bool editTangents(SplineCageData& cage, std::span<const u32> vertices, TangentMode mode, f64 unitsPerMm);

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
// Generated cages own fresh IDs. Edits must also verify authored identifiers.
bool validateSplineEdit(const SplineCageData& cage, std::string* error, bool generated = false);

struct SplineCopyExtrudeArgs {
    bool                 extrude               = false;
    bool                 vertexMode            = false;
    bool                 hasShift              = false;
    bool                 appendLegacyWallCells = false;
    Vec3d                shiftLocal{};
    std::span<const u32> selVerts;
    std::span<const u32> selSegs;
    std::span<const u32> selCells;
};

struct SplineExtrudeResult {
    bool                                             changed         = false;
    u32                                              copiedEdgeCount = 0;
    u32                                              railCount       = 0;
    std::vector<std::pair<std::string, std::string>> edgeCopies;
    std::vector<std::string>                         capEdges;
    std::vector<std::string>                         nextSelection;
    std::vector<u32>                                 copiedSegmentIndices;
    std::vector<u32>                                 copiedVertexIndices;
};

// Status codes: 0=Ok, 1=NoOp, 2=InvalidArgument.
u32 applySplineCopyOrExtrude(SplineCageData& cage,
                             const SplineCopyExtrudeArgs& args,
                             SplineExtrudeResult& out,
                             std::string* outError = nullptr);

} // namespace frame::spline_authoring
