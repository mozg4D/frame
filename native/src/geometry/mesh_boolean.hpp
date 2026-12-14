#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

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

// Polygon CSG Boolean (BVH triangle intersections + finite-segment constrained triangulation,
// winding classification and coplanar tie-breaking). Preserves UVs, cage edges and K.faces;
// incomplete triangulation or newly introduced exact Float32 edge defects reject publication.
bool computeMeshBoolean(const BooleanInput& input, CanonicalMesh& outMesh, JobSystem* jobs = nullptr);

// Computes signed volume of a closed triangle mesh (positive for outward CCW winding).
f64 computeSignedMeshVolume(const CanonicalMesh& mesh);

} // namespace frame::cad
