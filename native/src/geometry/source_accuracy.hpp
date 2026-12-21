#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/surface_builder.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::source_accuracy {

enum class AccuracyMode : u8 {
    Worker = 0,
    FastPatch = 1,
};

struct CachedPlanarProof {
    bool valid = false;
    bool isUnknown = false;
    std::string unknownReason;
    f64 shape = 0.0;
    f64 numeric = 0.0;
    bool matched = false;
};

struct WorkerCellAccuracyInput {
    bool hasCell = false;
    bool planar = false;
    std::vector<f64> positions; // 3 * V
    std::vector<u32> indices;   // 3 * T
    std::vector<std::pair<std::string, u32>> boundary;
    bool hasEnclosure = false;
    Vec3d enclosureMin{};
    Vec3d enclosureMax{};
    bool hasNativeEnclosure = false;
    Vec3d nativeEnclosureMin{};
    Vec3d nativeEnclosureMax{};
    CachedPlanarProof cachedPlanar{};
};

struct SourceAccuracyInput {
    AccuracyMode mode = AccuracyMode::FastPatch;
    const SplineCageData* cage = nullptr;
    const std::vector<cage_resolver::ResolvedCell>* fills = nullptr;

    // FastPatch mode inputs:
    fast_patch::FastPatchMode fpMode = fast_patch::FastPatchMode::Cad;
    std::vector<u32> edgeSubdivs; // indexed by segment index in cage->segments
    bool hasLocalBounds = false;
    Vec3d localBoundsMin{};
    Vec3d localBoundsMax{};
    // Optional per-fill cached planar proof (size 0 or fills->size()).
    std::vector<CachedPlanarProof> fpCachedPlanar;

    // Worker mode inputs:
    // Per-segment parameter arrays (size == cage->segments.size()).
    std::vector<std::vector<f64>> edgeParams;
    // Per-fill classified quad override (size == fills->size(); hasQuad == false when null).
    std::vector<u8> fillHasQuad;
    std::vector<surface_builder::ClassifiedQuad> fillQuads;
    // Per-fill built cell info (size == fills->size()).
    std::vector<WorkerCellAccuracyInput> workerCells;
};

struct SourceAccuracyResult {
    u32 version = 1u;
    std::string reference = "cubic-surface-complex";
    bool surfaceCertified = false;
    bool hasErrors = false;
    f64 surfaceError = 0.0;
    f64 tessellationError = 0.0;
    f64 numericError = 0.0;
    bool solidEnvelopeCertified = false;
    bool closedParameterization = false;
    u32 parameterComponents = 0u;
    bool boundaryMatched = false;
    std::string solidBand;
    bool hasEnclosingDomain = false;
    Vec3d enclosingMin{};
    Vec3d enclosingMax{};
    bool hasEnclosingError = false;
    f64 enclosingError = 0.0;
    std::vector<std::string> coarseReasons;
    std::string reason; // empty when null

    // Newly computed per-fill planar proofs (size == fills->size() when populated, for caller caching).
    std::vector<CachedPlanarProof> computedPlanarProofs;
};

SourceAccuracyResult computeSourceAccuracy(const SourceAccuracyInput& input);

} // namespace frame::source_accuracy
