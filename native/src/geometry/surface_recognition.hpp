#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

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
    // When fallback == "source-triangles", version == 3 vertex-ID triangles are also recorded here.
    std::vector<std::array<std::string, 3>> sourceTriangleVertIds;
    RecognitionReport           report{};
};

// Exact port of FrameGeometryKernel `recognitionSubset(positions, indices, ids)`.
void extractSubset(const f32* posPtr,
                   u32 vertCount,
                   const u32* idxPtr,
                   u32 idxCount,
                   std::span<const u32> faceIds,
                   std::vector<f32>& outVerts,
                   std::vector<u32>& outIndices);

// Exact port of FrameGeometryKernel `createEngineeringRecognition().recognize(positions, indices, options)`.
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
