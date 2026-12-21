#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io {

// =============================================================================
// Unified Web-Contract 3D & Vector CAD Decoders (Phase 5b)
// Single portable C++23 source shared by Frame.exe and wasm/frame-core.wasm.
// Zero Win32, DOM, GPU, or exception dependencies.
// =============================================================================

// -----------------------------------------------------------------------------
// 1. SVG (Full W3C Path M/L/H/V/C/S/Q/T/A/Z, Shapes, viewBox, <use>, transforms)
// -----------------------------------------------------------------------------

struct SvgDecodeOptions {
    bool strictNamespace = true; // Require xmlns="http://www.w3.org/2000/svg"
    bool preserveGroups  = true; // Preserve <g>/<a> hierarchy (PWA parity)
};

struct SvgObject {
    i32                 parentIndex = -1; // -1 = root
    std::string         name;
    bool                isSpline = false;
    std::array<f64, 12> matrix   = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; // 3x4 col-major (FM.pack)
    SplineCageData      cage{};
};

struct ParsedSvgScene {
    std::vector<SvgObject> objects;
};

bool decodeSvgWeb(std::span<const u8> bytes,
                  std::string_view fileName,
                  ParsedSvgScene& out,
                  std::string* outError = nullptr,
                  const SvgDecodeOptions& options = {});

// -----------------------------------------------------------------------------
// 2. 3MF (ZIP64 + CRC32 + Strict XML + Production Extension + Materials)
// -----------------------------------------------------------------------------

struct ThreeMfMaterial {
    std::string name;
    f64         h         = 0.0;  // 0..360
    f64         s         = 0.0;  // 0..100
    f64         l         = 50.0; // 0..100
    f64         rough     = 80.0; // 0..100
    f64         metal     = 0.0;  // 0..100
    f64         opac      = 0.0;  // 0..100 (0 = opaque)
    u8          alphaMode = 1;    // 1 = opaque, 3 = blend
    u32         rgba8     = 0xFFB4B4B4u;
};

struct ThreeMfMaterialRange {
    u32 start    = 0;
    u32 count    = 0;
    i32 material = -1; // Index into Parsed3mfScene::materials, or -1 if unassigned
};

struct ThreeMfMesh {
    std::vector<f32>                  positions; // vertexCount * 3 (Y-up in mm)
    std::vector<u32>                  indices;   // triangleCount * 3
    std::vector<ThreeMfMaterialRange> ranges;
};

struct ThreeMfObject {
    i32                 parentIndex = -1;
    std::string         name;
    std::array<f64, 12> matrix    = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; // 3x4 col-major (FM.pack)
    i32                 meshIndex = -1; // Index into Parsed3mfScene::meshes, or -1 for Group
};

struct Parsed3mfScene {
    std::vector<ThreeMfMaterial> materials;
    std::vector<ThreeMfMesh>     meshes;
    std::vector<ThreeMfObject>   objects;
};

bool decode3mfWeb(std::span<const u8> bytes,
                  Parsed3mfScene& out,
                  std::string* outError = nullptr);

// -----------------------------------------------------------------------------
// 3. DXF (ASCII & Binary R12/R13+, DOS/ANSI/UTF-8/UTF-16, Blocks, NURBS,
//    HATCH, MESH, 3DFACE/SOLID/TRACE, Exact Float32 Welding, Import Report)
// -----------------------------------------------------------------------------

struct DxfImportReport {
    std::string                version;
    std::string                encoding;
    bool                       hasUnits  = false;
    i32                        units     = 0;
    f64                        scale     = 1.0;
    u64                        entities  = 0;
    u64                        expanded  = 0;
    u64                        curves    = 0;
    u64                        triangles = 0;
    std::map<std::string, u64> skipped;
    std::map<std::string, u64> features;
    bool                       partial   = false;
};

struct DxfCurvePath {
    bool                              closed = false;
    std::vector<std::array<Vec3d, 4>> curves; // [p0, c1, c2, p3] in Frame Y-up mm
};

struct DxfItem {
    std::string               name;
    bool                      visible = true;
    bool                      isMesh  = false;
    std::vector<DxfCurvePath> paths;
    std::vector<f32>          vertices; // vertexCount * 3
    std::vector<u32>          indices;  // triangleCount * 3
};

struct ParsedDxfScene {
    std::vector<DxfItem> items;
    DxfImportReport      report{};
};

bool parseDxfWeb(std::span<const u8> bytes,
                 ParsedDxfScene& out,
                 std::string* outError = nullptr);

} // namespace frame::io
