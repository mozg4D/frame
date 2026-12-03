#pragma once

#include "geometry/canonical_mesh.hpp"

namespace frame::primitives {

// Clean sharp CAD Cube (6 faces, 12 triangles, split crease normals + UVs)
CanonicalMesh makeCube(f32 sizeX = 1.0f, f32 sizeY = 1.0f, f32 sizeZ = 1.0f);

// Clean CAD beveled cube with crisp flat faces (faceted shading via split shading vertices)
CanonicalMesh makeBeveledBox(f32 sizeX = 1.0f, f32 sizeY = 1.0f, f32 sizeZ = 1.0f, f32 bevel = 0.08f);

// Subdivided planar quad grid on XZ plane (Y = 0, facing +Y)
CanonicalMesh makePlane(f32 sizeX = 2.0f, f32 sizeZ = 2.0f, u32 segX = 4, u32 segZ = 4);

// Smooth UV sphere (tests normal-cone culling and specular highlights)
CanonicalMesh makeSphere(f32 radius = 0.55f, u32 segU = 24, u32 segV = 14);

// Smooth Torus (curved non-convex CAD/organic shape)
CanonicalMesh makeTorus(f32 majorR = 0.48f, f32 minorR = 0.18f, u32 segU = 28, u32 segV = 14);

// Mechanical cylinder (bottom-centered or centered CAD silhouette)
CanonicalMesh makeCylinder(f32 radius = 0.45f, f32 height = 1.0f, u32 segs = 24);

// Hollow cylindrical Tube (outer wall, inner wall, top & bottom rings)
CanonicalMesh makeTube(f32 outerR = 0.50f, f32 innerR = 0.32f, f32 height = 1.0f, u32 segs = 28);

// Closed solid Cone with smooth side & flat bottom cap
CanonicalMesh makeCone(f32 radius = 0.50f, f32 height = 1.1f, u32 segs = 24);

// Smooth Capsule (cylinder body + two hemisphere caps)
CanonicalMesh makeCapsule(f32 radius = 0.35f, f32 bodyHeight = 0.8f, u32 segU = 24, u32 segHemi = 8);

// High-detail procedural torus knot (~16k triangles, tests multi-workgroup meshlet amplification)
CanonicalMesh makeHeroTorusKnot(f32 radius = 2.4f, u32 tubularSegs = 256, u32 radialSegs = 32);

} // namespace frame::primitives
