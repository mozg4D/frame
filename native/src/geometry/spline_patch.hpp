#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/patch_lod.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame {

// Matches index.html FrameSpline `types` array order byte-for-byte.
enum class SplineShapeType : u8 {
    Spline      = 0,
    Square      = 1,
    Circle      = 2,
    Polyhedron  = 3,
    Text        = 4,
    Helix       = 5,
    Gear        = 6,
    Pulley      = 7,
    SplinePatch = 8,
    Extrude     = 9,
    Sweep       = 10,
    Lathe       = 11,
    Boolean     = 12,
    Cube        = 13,
    Cylinder    = 14,
    Tube        = 15,
    Sphere      = 16,
    Capsule     = 17,
    Nut         = 18,
    Washer      = 19,
    Bolt        = 20,
    Render      = 21,
    Instance    = 22,
    Cloner      = 23,
    Symmetry    = 24,
    Target      = 25,
    Unite       = 26,
    Count       = 27
};

constexpr u32 kSplineBlobMagic    = 0x31504C53u; // "SLP1" little-endian (index.html createFrameSplineCodec)
constexpr u32 kGeneratorSplinePatch = static_cast<u32>(SplineShapeType::SplinePatch);

const char* splineShapeTypeName(SplineShapeType type);

struct SplineParamEntry {
    std::string key;
    std::variant<f64, std::string, bool> value;
};

struct SplineVertex {
    std::string id;
    Vec3d       pos{};
};

struct SplineSegment {
    std::string id;
    u32         a = 0; // Index into SplineCageData::vertices
    u32         b = 0;
    Vec3d       ha{};  // Relative handle at endpoint a
    Vec3d       hb{};  // Relative handle at endpoint b
    std::string sequence;
    bool        hasSoft     = false;
    bool        soft        = false;
    bool        hasBoundary = false;
    bool        boundary    = false;
    std::optional<f64> approxAngle;
};

struct SplineSequence {
    std::string      id;
    bool             closed = false;
    u32              first  = kInvalidU32; // Index into vertices (kInvalidU32 == null)
    std::vector<u32> segments;             // Indices into segments
};

struct SplineFreeHandle {
    u32   vertex = 0;
    Vec3d in{};
    Vec3d out{};
};

struct SplineCellEdgeRef {
    u32  edge     = 0; // Index into SplineCageData::segments
    bool reversed = false;
};

struct SplineCell {
    std::vector<std::vector<SplineCellEdgeRef>> loops; // loops[0] = outer boundary, loops[1..] = holes
    u8   gridKind = 0; // Transient generator metadata: 0 = None, 1 = Sweep/Other, 2 = Lathe
    bool hasPlanar = false;
    bool planar = false;
};

struct SplineCageData {
    u16                           version     = 4;
    u32                           nextId      = 1;
    f64                           approxAngle = 10.0;
    std::vector<SplineVertex>     vertices;
    std::vector<SplineSegment>    segments;
    std::vector<SplineSequence>   sequences;
    std::vector<SplineFreeHandle> freeHandles;
    std::vector<SplineCell>       sourceCells;
};

// Invert the same binary factor used on import. Multiplication by
// 1000 can move an unedited coordinate on successive saves.
inline Vec3d splineMillimetres(Vec3d v) {
    return {v.x / 0.001, v.y / 0.001, v.z / 0.001};
}

// Convert an authored cage between length units. A free end and a segment
// end are both vectors in the same local coordinates as their vertex.
inline void rescaleSplineCage(SplineCageData& cage, f64 scale) {
    if (scale == 1.0) return;
    for (auto& v : cage.vertices) v.pos = v.pos * scale;
    for (auto& s : cage.segments) { s.ha = s.ha * scale; s.hb = s.hb * scale; }
    for (auto& h : cage.freeHandles) { h.in = h.in * scale; h.out = h.out * scale; }
}

// Scans existing base-36/decimal IDs so minted IDs can never collide after stale nextId (e.g. Planar Boolean / imports).
inline u32 syncSplineNextId(const SplineCageData& cage) {
    const size_t minCount = cage.vertices.size() + cage.segments.size() + cage.sequences.size();
    u32 needed = static_cast<u32>(std::min<size_t>(minCount + 1u, std::numeric_limits<u32>::max() - 1u));
    needed = std::max(needed, std::max(1u, cage.nextId));
    auto scanId = [&](const std::string& id) {
        if (id.size() < 2u) return;
        u64 val = 0u;
        for (size_t i = 1u; i < id.size(); ++i) {
            const unsigned char ch = static_cast<unsigned char>(id[i]);
            u32 digit = 0u;
            if (ch >= '0' && ch <= '9') digit = ch - '0';
            else if (ch >= 'a' && ch <= 'z') digit = 10u + (ch - 'a');
            else if (ch >= 'A' && ch <= 'Z') digit = 10u + (ch - 'A');
            else return;
            val = val * 36u + digit;
            if (val >= static_cast<u64>(std::numeric_limits<u32>::max() - 1u)) return;
        }
        const u32 cand = static_cast<u32>(val + 1u);
        if (cand > needed) needed = cand;
    };
    for (const auto& v : cage.vertices) scanId(v.id);
    for (const auto& s : cage.segments) scanId(s.id);
    for (const auto& q : cage.sequences) scanId(q.id);
    return needed;
}

inline bool isValidSplineCageGeometry(const SplineCageData& cage) {
    const size_t vc = cage.vertices.size();
    for (const auto& v : cage.vertices) {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) return false;
    }
    for (const auto& s : cage.segments) {
        if (s.a >= vc || s.b >= vc) return false;
        if (!std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) return false;
    }
    for (const auto& fh : cage.freeHandles) {
        if (fh.vertex >= vc) return false;
        if (!std::isfinite(fh.in.x) || !std::isfinite(fh.in.y) || !std::isfinite(fh.in.z) ||
            !std::isfinite(fh.out.x) || !std::isfinite(fh.out.y) || !std::isfinite(fh.out.z)) return false;
    }
    return true;
}

struct SplineAuthoringBlob {
    SplineShapeType               type = SplineShapeType::Spline;
    std::vector<SplineParamEntry> params;
    std::optional<SplineCageData> data;

    std::optional<f64>         findNumberParam(std::string_view key) const;
    std::optional<bool>        findBoolParam(std::string_view key) const;
    std::optional<std::string> findStringParam(std::string_view key) const;
};

// Optional face-varying patchUV metadata (matching Frame's binary HASH `patchUV` record).
struct PatchUvTable {
    std::vector<std::vector<Vec2f>>                      byIndex;
    std::unordered_map<std::string, std::vector<Vec2f>>  byKey;
};

enum class SplinePatchMode : u8 {
    Cad     = 0, // Adaptive per-edge RMF-Ribbon + normal-twist + progressive CAD transitions
    Organic = 1, // Single-pass Ferguson/Farin/Charrot-Gregory analytic-normal smooth subdivision
};

struct RmfRibbonLayout;

struct SplinePatchOptions {
    SplinePatchMode     mode        = SplinePatchMode::Cad;
    u32                 subdiv      = 6;      // 1..256 (used directly in Organic mode, or upper cap in CAD)
    f32                 lodScale    = 1.0f;   // Selected tier / full detail
    bool                fastSurface = true;
    bool                autoLod     = true;
    const PatchUvTable* patchUV     = nullptr;
    f64                 coordScale  = 1.0;
    std::weak_ptr<const RmfRibbonLayout>* outLayout = nullptr;
    patch_lod::Profile* outLodProfile = nullptr; // Optional synchronous full-plan output in mm.
};

// Byte-for-byte compatible with index.html createFrameSplineCodec (SPL1 magic 0x31504c53).
bool validSplineBoundaries(const SplineCageData& cage);
// The authoring bridge embeds the SPL1 v4 cell section before its next field.
bool readSplineCells(std::span<const u8> bytes, SplineCageData& cage, size_t& used);
// Validate the cell section against compact [a,b] segment indices. During
// encoding only, vertexCells names single rims staged as vertex indices in
// five-byte ref slots. Resolve those slots in place before publication.
// A v3 scratch section instead returns (edge << 1) | reversed per vertex.
bool resolveSplineCells(u32 vertexCount, std::span<const u32> endpoints, u16 version,
                        std::span<u8> bytes, std::span<const u32> vertexCells);
bool decodeSplineBlob(std::span<const u8> bytes, SplineAuthoringBlob& out, std::string* outError = nullptr);
bool encodeSplineBlob(SplineShapeType type, std::span<const SplineParamEntry> params,
                      const SplineCageData* cage, f64 scale, std::vector<u8>& outBytes, std::string* outError = nullptr);
inline bool encodeSplineBlob(const SplineAuthoringBlob& blob, std::vector<u8>& bytes, std::string* error = nullptr) {
    return encodeSplineBlob(blob.type, blob.params, blob.data ? &*blob.data : nullptr, 1.0, bytes, error);
}
// Plain Target records have no cage and at most one canonical object ID.
bool encodeTargetBlob(Guid128 object, std::vector<u8>& outBytes);

// Returns cage.sourceCells when authored, or extracts manifold cells from closed sequences/cycles.
std::vector<SplineCell> resolveSplineCells(const SplineCageData& cage);

// Join consecutive cut spans between authored rims, retaining loose ends and holes.
void connectSplineCellPaths(SplineCageData& cage, size_t firstEdge);

// Evaluates a SplineCageData (2..5-sided Gregory/Organic patches + flat caps + analytical normals + UVs + cage edge flags)
// directly into CanonicalMesh.
bool evaluateSplinePatch(const SplineCageData& cage,
                         const SplinePatchOptions& options,
                         CanonicalMesh& outMesh,
                         std::string* outError = nullptr);

// Pure data-only Generator implementation for SYNC-001 (AuthoringBlob -> CanonicalMesh).
// Accepts either a raw SPL1 SplineAuthoringBlob (type Spline or SplinePatch) in `input.payload`.
class SplinePatchGenerator final : public IGeometryGenerator {
public:
    const char* name() const override { return "SplinePatch"; }
    bool generate(const GeneratorInputBlob& input, CanonicalMesh& outMesh) const override;
};

// Helper: constructs a smooth curved spherical/rounded quad-cage cube (6 curved 4-sided Gregory cells) for testing/demos.
SplineCageData makeTestCurvedCubeCage(f32 halfExtent = 1.0f, f32 bulge = 0.35f);

} // namespace frame
