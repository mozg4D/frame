#pragma once

#include "geometry/spline_generators.hpp"
#include "geometry/uv_tools.hpp"
#include <initializer_list>

namespace frame::test {

// Drive the same metre-to-mm cage builder and surface evaluator as SceneStore.
// Planar extrusions can publish a mesh directly. Other cages use the CAD plan.
inline bool generatorMesh(const spline_generators::CageGenerator& gen,
                          std::initializer_list<SplineCageData> profiles,
                          CanonicalMesh& mesh) {
    mesh = {};
    SplineCageData cage;
    if (!spline_generators::buildGeneratorCageMeters(gen, profiles, cage, nullptr, &mesh)) return false;
    if (!mesh.indices.empty()) return true;
    return evaluateSplinePatch(cage, SplinePatchOptions{.coordScale = 1000.}, mesh);
}

inline bool projectUv(CanonicalMesh& mesh, uv_tools::UnwrapMethod method = uv_tools::UnwrapMethod::Atlas,
                      f64 padding = .01, f64 scale = 1, u32 axis = 1) {
    uv_tools::UvFaces faces{};
    faces.positions = mesh.positions;
    faces.indices = mesh.indices;
    faces.method = method;
    faces.axis = axis;
    faces.padding = padding;
    faces.scale = scale;
    std::vector<Vec2f> projected(mesh.indices.size());
    if (!uv_tools::projectUvFaces(faces, projected, {})) return false;
    mesh.hasAuthoredUv = true;
    mesh.computeCreaseNormals(projected);
    mesh.recomputeBounds();
    return true;
}

} // namespace frame::test
