#include "scene/scene_store.hpp"
#include <cassert>
#include <cmath>
#include <iostream>

// G16-02 / G16-03. Keep authored precision independent of the GPU normals.
int main() {
    using namespace frame;
    CanonicalMesh mesh;
    plants::PlantParams plant;
    StockAssetParams stock;
    for (const double degrees : {44.1, std::nextafter(44., 45.), 0., 180.}) {
        mesh.creaseAngleDeg = degrees;
        plant.creaseAngleDeg = degrees;
        stock.creaseAngleDeg = degrees;
        assert(mesh.creaseAngleDeg == degrees);
        assert(plant.creaseAngleDeg == degrees);
        assert(stock.creaseAngleDeg == degrees);
    }
    cad::UniteParams unite;
    for (const double mm : {0.03, std::nextafter(0.03, 1.), 0., 8.}) {
        const auto before = unite;
        unite.smoothingMm = mm;
        assert(unite.smoothingMm == mm);
        assert(unite != before);
        const auto repeat = unite;
        assert(unite == repeat);
    }
    for (const u32 samples : {1u, 2147483647u, 2147483648u, UINT32_MAX}) {
        assert(CameraParams::clampSamples(static_cast<double>(samples)) == samples);
    }
    assert(CameraParams::clampSamples(1.5) == 2u);
    assert(CameraParams::clampSamples(-1e100) == 1u);
    assert(CameraParams::clampSamples(1e100) == UINT32_MAX);
    std::cout << "sizeof mesh, plant, stock, unite: " << sizeof(mesh) << ' ' << sizeof(plant)
              << ' ' << sizeof(stock) << ' ' << sizeof(cad::UniteParams) << '\n';
}
