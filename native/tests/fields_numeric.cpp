#include "scene/scene_store.hpp"
#include "render/sample_count.hpp"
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
    // Exercise CPU arithmetic for large camera counts without scheduling a render.
    for (const u32 total : {1u, 8u, 9u, 0x80000000u, UINT32_MAX - 7u, UINT32_MAX}) {
        for (u32 batch = 1; batch <= 16; ++batch) {
            const u64 expected = (static_cast<u64>(total) + batch - 1u) / batch;
            assert(render::sampleBatchCount(total, batch) == expected);
            const u64 accumulated = static_cast<u64>(total - 1u) + batch;
            assert(render::addSampleCount(total - 1u, batch) == std::min<u64>(accumulated, UINT32_MAX));
        }
    }
    assert(render::addSampleCount(UINT32_MAX - 1u, 16u) == UINT32_MAX);
    assert(render::pendingSamplePercent(0x80000000u, UINT32_MAX) == 50u);
    assert(render::pendingSamplePercent(UINT32_MAX, UINT32_MAX) == 99u);
    assert(render::pendingSamplePercent(0u, 0u) == 0u);
    std::cout << "sizeof mesh, plant, stock, unite: " << sizeof(mesh) << ' ' << sizeof(plant)
              << ' ' << sizeof(stock) << ' ' << sizeof(cad::UniteParams) << '\n';
}
