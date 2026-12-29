#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <span>
#include <string>

namespace frame::cad {

enum class BooleanOp : u8 {
    Union     = 0,
    Subtract  = 1, // A - B
    Intersect = 2, // A & B
};

inline const char* booleanOpLabel(BooleanOp op) {
    switch (op) {
    case BooleanOp::Union:     return "Union";
    case BooleanOp::Subtract:  return "Subtract";
    case BooleanOp::Intersect: return "Intersect";
    }
    return "Union";
}

struct BooleanInput {
    const CanonicalMesh* meshA    = nullptr;
    Mat4d                xformA   = Mat4d::identity();
    u32                  baseMatA = kInvalidU32;

    const CanonicalMesh* meshB    = nullptr;
    Mat4d                xformB   = Mat4d::identity();
    u32                  baseMatB = kInvalidU32;

    BooleanOp            op       = BooleanOp::Subtract;
};

struct BooleanPart {
    const CanonicalMesh* mesh    = nullptr;
    Mat4d                xform   = Mat4d::identity();
    u32                  baseMat = kInvalidU32;
};

struct BooleanEvalMeta {
    bool trusted        = false;
    bool empty          = false;
    bool disjointBounds = false;
    std::string error;
};

// Polygon CSG Boolean (BVH triangle intersections + finite-segment constrained triangulation,
// winding classification and coplanar tie-breaking). Preserves UVs, cage edges and K.faces;
// incomplete triangulation or newly introduced exact Float32 edge defects reject publication.
bool computeMeshBoolean(const BooleanInput& input, CanonicalMesh& outMesh, JobSystem* jobs = nullptr);

// Multi-part Polygon CSG Boolean: passes each operand's parts directly to the shared
// boolean_kernel so overlapping parts within an operand branch are resolved via exact Union
// before the A op B evaluation (1:1 parity with PWA evaluateBoolean).
bool computeMeshBooleanParts(std::span<const BooleanPart> partsA,
                             std::span<const BooleanPart> partsB,
                             BooleanOp op,
                             CanonicalMesh& outMesh,
                             JobSystem* jobs = nullptr,
                             BooleanEvalMeta* outMeta = nullptr);

// Computes signed volume of a closed triangle mesh (positive for outward CCW winding).
f64 computeSignedMeshVolume(const CanonicalMesh& mesh);

} // namespace frame::cad
