#pragma once

#include "geometry/spline_generators.hpp"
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

} // namespace frame::test
