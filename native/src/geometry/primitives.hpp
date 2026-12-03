#pragma once

#include "geometry/canonical_mesh.hpp"

namespace frame::primitives {

// Clean CAD beveled cube with crisp flat faces (faceted shading via split shading vertices)
CanonicalMesh makeBeveledBox(f32 sizeX = 1.0f, f32 sizeY = 1.0f, f32 sizeZ = 1.0f, f32 bevel = 0.08f);

// Smooth UV sphere (tests normal-cone culling and specular highlights)
CanonicalMesh makeSphere(f32 radius = 0.55f, u32 segU = 24, u32 segV = 14);

// Smooth Torus (curved non-convex CAD/organic shape)
CanonicalMesh makeTorus(f32 majorR = 0.48f, f32 minorR = 0.18f, u32 segU = 28, u32 segV = 14);

// Mechanical flanged cylinder (CAD silhouette)
CanonicalMesh makeCylinder(f32 radius = 0.45f, f32 height = 1.0f, u32 segs = 24);

// High-detail procedural torus knot (~16k triangles, tests multi-workgroup meshlet amplification)
CanonicalMesh makeHeroTorusKnot(f32 radius = 2.4f, u32 tubularSegs = 256, u32 radialSegs = 32);

} // namespace frame::primitives
