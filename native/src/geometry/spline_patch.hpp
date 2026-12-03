#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <array>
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

struct SplinePatchOptions {
    u32                 subdiv  = 6;     // Fixed uniform subdivision (1..32, matches `fsubdivision`)
    bool                fastSurface = true;
    bool                autoLod     = false;
    const PatchUvTable* patchUV     = nullptr;
};

// Byte-for-byte compatible with index.html createFrameSplineCodec (SPL1 magic 0x31504c53).
bool decodeSplineBlob(std::span<const u8> bytes, SplineAuthoringBlob& out, std::string* outError = nullptr);
bool encodeSplineBlob(const SplineAuthoringBlob& blob, std::vector<u8>& outBytes, std::string* outError = nullptr);

// Matches index.html fastPatchLodChain(fullN): [N, round(N/2), round(N/4), 1] deduplicated.
std::vector<u32> splinePatchLodChain(u32 fullSubdiv);

// Returns cage.sourceCells when authored, or extracts manifold cells from closed sequences/cycles.
std::vector<SplineCell> resolveSplineCells(const SplineCageData& cage);

// Evaluates a SplineCageData (2..5-sided Gregory patches + flat caps + analytical normals + UVs + cage edge flags)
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
