#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace frame::cage_resolver { struct ResolveDiagnostics; }

namespace frame::surface_recognition {

struct RecognitionOptions {
    f64                tolerance         = 0.0;   // <= 0 -> auto max(scale * 0.003, 1e-7)
    f64                assemblyTolerance = 0.0;   // <= 0 -> uses tolerance
    f64                featureAngle      = 28.0;  // degrees
    u32                angle             = 0;     // 0 -> default (10 or 5 for layered)
    bool               splitParts        = true;
    bool               requireComplete   = false;
    bool               hasGroups         = false;
    std::vector<i32>   groups;
};

struct SourceTopologyInfo {
    bool valid               = false;
    u32  components          = 0;
    i32  eulerCharacteristic = 0;
};

struct SurfaceCheck {
    SourceTopologyInfo source;
    std::vector<std::array<u32, 3>> triangles;

    bool accepts(const SplineCageData& cage, const cage_resolver::ResolveDiagnostics& diagnostics,
                 std::span<const f64> positions, std::span<const u32> indices) const;
};

struct RegionReport {
    std::string        kind;
    u32                triangles = 0;
    std::optional<f64> error;
};

struct CandidateSurfaces {
    bool present   = false;
    u32  planes    = 0;
    u32  cylinders = 0;
    u32  cones     = 0;
    u32  spheres   = 0;
};

struct RecognitionReport {
    f64                tolerance             = 0.0;
    u32                inputTriangles        = 0;
    u32                unrecognizedTriangles = 0;
    u32                degenerate            = 0;
    u32                duplicates            = 0;
    u32                nonManifold           = 0;
    u32                planes                = 0;
    u32                cylinders             = 0;
    u32                cones                 = 0;
    u32                spheres               = 0;
    bool               hasRevolvedBands      = false;
    u32                revolvedBands         = 0;
    bool               hasExtrudedContours   = false;
    u32                extrudedContours      = 0;
    std::optional<f64> profileTolerance;
    u32                vertices              = 0;
    u32                segments              = 0;
    bool               hasPlanarLoops        = false;
    u32                planarLoops           = 0;
    bool               hasPartsCounts        = false;
    u32                components            = 0;
    u32                recognizedComponents  = 0;
    std::string        fallback;
    u32                retainedTriangles     = 0;
    CandidateSurfaces  candidateSurfaces{};
    SourceTopologyInfo sourceTopology{};
    std::vector<RegionReport> regions;
    std::string        reason;
    f64                milliseconds          = 0.0;
};

struct RecognizedPart {
    SplineCageData   data{};
    bool             closed = false;
    std::vector<u32> faces; // original source triangle indices
};

struct RecognitionResult {
    bool                        hasParts = false;
    std::vector<RecognizedPart> parts;
    bool                        hasData  = false;
    SplineCageData              data{};
    RecognitionReport           report{};
};

// All indices refer to the input except for indices, which index the compact
// vertex list. Preserve face and corner order for UVs and material masks.
struct MeshRemainder {
    std::vector<u32> faces;
    std::vector<u32> sourceVertices;
    std::vector<u32> indices;
};

bool buildRemainder(u32 vertexCount, std::span<const u32> indices,
                    std::span<const u8> accepted, MeshRemainder& out);

// Accepts either Float32 (`posF32`) or Float64 (`posF64`) positions (one of them non-null).
bool recognizeMesh(const f32* posF32,
                   const f64* posF64,
                   u32 vertCount,
                   const u32* idxPtr,
                   u32 idxCount,
                   const RecognitionOptions& options,
                   RecognitionResult& outResult,
                   std::string* outError = nullptr);

} // namespace frame::surface_recognition
