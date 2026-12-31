#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace frame::cage_resolver { struct ResolveDiagnostics; }

namespace frame::surface_recognition {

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

// Single-cage bodies and independent groups use the same validation. Source
// faces are retained only while a remainder still needs to be compacted.
struct RecognitionResult {
    std::vector<std::vector<SplineCageData>> batches;
    std::vector<u8> accepted;
    bool faceted = false;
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
                   RecognitionResult& outResult,
                   std::string* outError = nullptr);

} // namespace frame::surface_recognition
