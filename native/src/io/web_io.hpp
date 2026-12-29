#pragma once

#include "core/expansion_budget.hpp"
#include "core/frame_value.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <numeric>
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

// Visit leaves in parameter order. Stop at representable precision even
// for a degenerate span, keeping the host stack independent of refinement.
template<class Fit>
bool fitIntervals(f64 a, f64 b, ExpansionBudget& budget, size_t bytesPerSplit, Fit fit) {
    std::vector<f64> ends;
    for (;;) {
        bool split = false;
        if (!fit(a, b, split)) return false;
        if (split) {
            const f64 mid = std::midpoint(a, b);
            if (a == mid || b == mid || !budget.take(bytesPerSplit)) return false;
            ends.push_back(b);
            b = mid;
        } else {
            if (ends.empty()) return true;
            a = b;
            b = ends.back();
            ends.pop_back();
        }
    }
}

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

// -----------------------------------------------------------------------------
// 4. STEP ISO 10303-21 Part-21 B-Rep Decoder (via shared surface_builder)
// -----------------------------------------------------------------------------

struct StepDecodeOptions {
    bool rejectAssemblies = true; // PWA contract: reject MAPPED_ITEM / non-identity ITEM_DEFINED_TRANSFORMATION
};

struct StepPart {
    std::string      name;
    std::vector<f32> vertices; // vertexCount * 3 (Frame Y-up mm)
    std::vector<u32> indices;  // triangleCount * 3
};

struct ParsedStepScene {
    std::vector<StepPart> parts;
};

bool parseStepWeb(std::span<const u8> bytes,
                  ParsedStepScene& out,
                  std::string* outError = nullptr,
                  const StepDecodeOptions& options = {});

// -----------------------------------------------------------------------------
// 5. glTF 2.0 / GLB Decoder (All 13 Extensions, Welding, Skinning, Skeleton)
// -----------------------------------------------------------------------------

struct GltfExternalResource {
    std::string_view    uri;
    std::span<const u8> bytes; // Borrowed for the synchronous decode.
    bool                missing = false;
};

struct GltfDecodeOptions {
    f64  units             = 1000.0; // PWA mm = 1000.0; Frame.exe meters = 1.0
    bool allowSkeletonOnly = false;
    bool strictExtensions  = false;  // If true, fail on unsupported extensionsRequired
    bool strictValidation  = false;  // If true, fail on malformed buffers/nodes/indices (desktop GLB strict tests)
    // Synchronous file hosts may resolve a URI on first use, while browser workers receive a preloaded table.
    std::function<bool(std::string_view, std::span<const u8>&)> externalResource;
    // Opt in only if BIN and explicit resources outlive all image payload reads.
    bool borrowInputImages = false;
};

struct GltfWebTexTransform {
    bool hasOffset   = false;
    f64  offset[2]   = {0.0, 0.0};
    bool hasScale    = false;
    f64  scale[2]    = {1.0, 1.0};
    bool hasRotation = false;
    f64  rotation    = 0.0;
    bool hasTexCoord = false;
    i32  texCoord    = 0;
};

struct GltfWebMaterial {
    std::string         name;
    f64                 h               = 0.0;   // 0..360
    f64                 s               = 0.0;   // 0..100
    f64                 l               = 100.0; // 0..100
    f64                 rough           = 100.0; // 0..100
    f64                 metal           = 100.0; // 0..100
    f64                 emm             = 0.0;   // 0..100
    f64                 opac            = 0.0;   // 0..100
    f64                 bump            = 100.0; // 0..500
    f64                 aoStrength      = 100.0; // 0..100
    u8                  alphaMode       = 1;     // 1=OPAQUE, 2=MASK, 3=BLEND
    f64                 alphaCutoff     = 50.0;  // 0..100
    f64                 ior             = 1.5;
    f64                 transmission    = 0.0;   // 0..100
    i32                 normalImage     = -1;
    i32                 aoImage         = -1;
    i32                 image           = -1;
    i32                 emissionImage   = -1;
    bool                hasEmissionFactor = false;
    std::array<f64, 3>  emissionFactor  = {0.0, 0.0, 0.0};
    i32                 metalRoughImage = -1;
    i32                 texcoord        = 0;
    bool                hasTransform    = false;
    GltfWebTexTransform transform{};
};

struct GltfWebImage {
    bool            valid = false;
    std::string     name;
    std::vector<u8> bytes;
    std::span<const u8> borrowed;
    std::span<const u8> payload() const { return borrowed.empty() ? std::span<const u8>(bytes) : borrowed; }
};

struct GltfWebMaterialRange {
    u32 start    = 0;
    u32 count    = 0;
    i32 material = -1;
};

struct GltfWebMorphTarget {
    std::vector<std::pair<u32, Vec3f>> deltas; // (welded vertex index, delta in scaled units)
};

struct GltfWebMesh {
    std::string                       name;
    std::vector<f32>                  positions;   // vertexCount * 3
    std::vector<u32>                  indices;     // triangleCount * 3
    bool                              hasUV        = false;
    std::vector<f32>                  uv;          // triangleCount * 6 (per-corner u,v)
    bool                              hasSkin      = false;
    std::vector<u16>                  skinJoints;  // vertexCount * 4
    std::vector<f32>                  skinWeights; // vertexCount * 4
    std::vector<GltfWebMaterialRange> ranges;
    std::vector<GltfWebMorphTarget>   morphTargets; // From primitive[0].targets[].POSITION (for desktop MorphTag)
};

struct GltfWebObject {
    i32                 parentIndex = -1;
    std::string         name;
    std::array<f64, 12> matrix      = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    i32                 meshIndex   = -1; // Index into ParsedGltfScene::meshes, or -1 for Group
    i32                 gltfNodeIndex = -1;
};

struct GltfSkelNode {
    i32                 index     = 0;
    std::string         name;
    i32                 parent    = -1;
    std::vector<i32>    children;
    bool                hasMatrix = false;
    std::array<f64, 16> matrix    = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::array<f64, 3>  t         = {0, 0, 0};
    std::array<f64, 4>  r         = {0, 0, 0, 1};
    std::array<f64, 3>  s         = {1, 1, 1};
    i32                 skin      = -1;
    i32                 mesh      = -1;
};

struct GltfSkelSkin {
    i32                              index    = 0;
    std::string                      name;
    i32                              skeleton = -1;
    std::vector<i32>                 joints;
    std::vector<std::array<f64, 16>> inverseBindMatrices;
};

struct GltfSkelSampler {
    bool             valid         = false;
    std::vector<f64> times;
    std::vector<f64> values;
    u32              comps         = 1;
    std::string      interpolation = "LINEAR";
};

struct GltfSkelChannel {
    i32         node    = -1;
    std::string path;
    i32         sampler = -1;
};

struct GltfSkelAnimation {
    i32                          index    = 0;
    std::string                  name;
    f64                          duration = 0.0;
    std::vector<GltfSkelChannel> channels;
    std::vector<GltfSkelSampler> samplers;
};

struct GltfSkinnedMeshRef {
    i32         nodeIndex = -1;
    i32         meshIndex = -1; // Index into ParsedGltfScene::meshes
    i32         gltfMeshIndex = -1;
    i32         skinIndex = -1;
    std::string name;
};

struct GltfWebSkeletonData {
    std::vector<GltfSkelNode>      nodes;
    std::vector<GltfSkelSkin>      skins;
    std::vector<GltfSkelAnimation> animations;
    std::vector<GltfSkinnedMeshRef> skinnedMeshes;
    f64                            units = 1000.0;
};

struct GltfSkippedPrimitive {
    i32         mesh      = 0;
    i32         primitive = 0;
    std::string reason;
};

struct GltfSkippedNode {
    i32         node   = 0;
    std::string reason;
};

struct GltfImportReport {
    std::vector<std::string>          missingBuffers;
    std::vector<std::string>          missingImages;
    std::vector<std::string>          skippedImages;
    std::vector<GltfSkippedPrimitive> skippedPrimitives;
    std::vector<i32>                  skippedMeshes;
    std::vector<GltfSkippedNode>      skippedNodes;
    std::vector<std::string>          unsupportedExtensions;
    std::vector<std::string>          ignoredFeatures;
};

struct ParsedGltfScene {
    std::vector<GltfWebMaterial> materials;
    std::vector<GltfWebImage>    images;
    std::vector<GltfWebMesh>     meshes;
    std::vector<GltfWebObject>   objects;
    bool                         hasSkeletonData = false;
    GltfWebSkeletonData          skeletonData{};
    GltfImportReport             report{};
};

// The input owns the GLB binary span throughout the decode. A worker may
// resolve external resources between parsing and decoding the same document.
struct GltfDocument {
    hash::FrameValue doc;
    std::span<const u8> binChunk{};
    bool hasBin = false;

    bool read(std::span<const u8> primaryBytes, bool strict, std::string* error);
    std::vector<std::string_view> externalUris() const;
    bool decode(std::span<const GltfExternalResource> externalResources,
                ParsedGltfScene& out, std::string* error, const GltfDecodeOptions& options) const;
};

bool decodeGltfWeb(std::span<const u8> primaryBytes,
                   std::span<const GltfExternalResource> externalResources,
                   ParsedGltfScene& out,
                   std::string* outError = nullptr,
                   const GltfDecodeOptions& options = {});

} // namespace frame::io
