#pragma once

#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace frame::cage_resolver {

// Only exact axis planes can omit the local plane clusters. An oblique
// profile, even when globally planar, needs the resolver's oriented walk.
inline bool axisAlignedProfile(size_t spans, const auto& controls) {
    if (!spans) return false;
    const Vec3d origin = controls(0)[0];
    bool x = true, y = true, z = true;
    for (size_t i = 0; i < spans; ++i) {
        const Vec3d* cp = controls(i);
        for (size_t k = 0; k < 4; ++k) {
            x &= cp[k].x == origin.x;
            y &= cp[k].y == origin.y;
            z &= cp[k].z == origin.z;
        }
        if (!x && !y && !z) return false;
    }
    return true;
}

struct ResolveOptions {
    f64 tolerance = 1e-7;
    std::string_view previousSelectionKey{};
};

enum class ResolveStatus : u8 {
    Unresolved = 0,
    SurfaceOpen = 1,
    ClosedCandidate = 2,
};

struct ResolvedCell {
    u32 id = 0;
    bool planar = false;
    bool hasArea = false;
    f64 area = 0.0;
    u32 sides = 0;
    std::vector<std::vector<SplineCellEdgeRef>> loops;
};

struct ResolveDiagnostics {
    bool hasReason = false;
    std::string reason;
    bool geometricIntersectionCheck = false;
    bool externalShellValidator = false;
    std::string guarantee = "combinatorial-only";
    u32 maxCandidateSides = 5;

    bool hasPlanes = false;
    u32 planes = 0;
    bool hasPlanarRegions = false;
    u32 planarRegions = 0;
    bool hasPlanarHoles = false;
    u32 planarHoles = 0;
    bool hasPlanarRule = false;
    std::string planarRule = "even-odd";

    bool hasCycleVisits = false;
    u32 cycleVisits = 0;
    bool planarCycleShortcut = false;

    bool hasInternalPlanarPartitionsSkipped = false;
    u32 internalPlanarPartitionsSkipped = 0;

    bool hasCandidates = false;
    u32 candidates = 0;

    bool hasSearchNodes = false;
    u32 searchNodes = 0;
    bool hasImprovingSolutions = false;
    u32 improvingSolutions = 0;
    bool hasScore = false;
    f64 score = 0.0;
    bool hasAmbiguousSelection = false;
    bool ambiguousSelection = false;
    bool forcedSelection = false;
    u32 ignoredAmbiguousCells = 0;
    u32 independentSearches = 0;
    bool partial = false;
    bool selectionReused = false;

    bool hasUnresolvedBoundary = false;
    std::vector<u32> unresolvedBoundary;
    bool hasEulerCharacteristic = false;
    i32 eulerCharacteristic = 0;
    bool hasComponents = false;
    u32 components = 0;
    bool hasPinchedVertices = false;
    u32 pinchedVertices = 0;
    bool hasVertexManifold = false;
    bool vertexManifold = true;
    bool hasGenus = false;
    f64 genus = 0.0;

    u32 coincidentSpans = 0;
    bool translatedRings = false;
    bool hasPlanarSideLimitNull = true;
    std::vector<u32> supportedSides = {2u, 3u, 4u, 5u};
};

struct ResolveResult {
    ResolveStatus status = ResolveStatus::Unresolved;
    bool sourceClosed = false;
    bool reusedPrevious = false;
    std::string selectionKey;
    std::vector<ResolvedCell> fills;
    std::vector<ResolvedCell> discarded;
    std::vector<ResolvedCell> shell;
    std::vector<u32> boundaryEdges;
    std::vector<u32> unusedEdges;
    bool hasRingHardEdges = false;
    std::vector<u32> ringHardEdges; // Indices into SplineCageData::segments
    ResolveDiagnostics diagnostics;
};

// Skip the optional fast path for small cages before packing the full input.
inline bool translatedRingCandidate(size_t sequences) { return sequences >= 1000u; }
// Fast path for matching translated planar rings connected by straight rails.
// Returns false if the cage does not satisfy the translated-ring certificate.
bool resolveTranslatedRingCells(const SplineCageData& cage, ResolveResult& outResult);

// Full spatial cage topology resolver.
// Returns false (with optional outError) on invalid inputs such as coincident endpoints.
bool resolveCage(const SplineCageData& cage,
                 const ResolveOptions& options,
                 ResolveResult& outResult,
                 std::string* outError = nullptr);

// Shared sweep-line even-odd nesting.
struct PlanarNestRegion {
    u32 component = 0u;
    std::vector<Vec2d> poly;
    f64 area = 0.0;
    i32 parent = -1;
};

void nestPlanarRegions(std::vector<PlanarNestRegion>& regions,
                       std::vector<std::vector<u32>>& outChildren,
                       f64 eps);

// Convenience wrapper returning just the oriented SplineCell list for native callers.
std::vector<SplineCell> takeCageCells(ResolveResult&& resolved);
std::vector<SplineCell> resolveCageCells(const SplineCageData& cage);

} // namespace frame::cage_resolver
