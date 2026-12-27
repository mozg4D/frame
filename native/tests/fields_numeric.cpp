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
    for (const u32 total : {1u, 7u, 8u, 9u, 16u, 17u, 1u << 24u, (1u << 24u) + 1u,
                            0x80000000u, UINT32_MAX - 7u, UINT32_MAX}) {
        for (u32 batch = 1; batch <= 16; ++batch) {
            const u64 expected = (static_cast<u64>(total) + batch - 1u) / batch;
            assert(render::sampleBatchCount(total, batch) == expected);
            const u64 accumulated = static_cast<u64>(total - 1u) + batch;
            assert(render::addSampleCount(total - 1u, batch) == std::min<u64>(accumulated, UINT32_MAX));
            for (const u64 index : {u64{0}, expected / 2u, expected - 1u}) {
                const u64 first = index * batch;
                const u64 end = std::min<u64>(first + batch, total);
                // The frame index can survive a reset and differs from the sample ordinal.
                const auto range = render::pathSampleBatch(static_cast<u32>(first), batch, total, UINT32_MAX, true);
                assert(range.first == first && range.count == end - first && !range.saturated);
                assert(static_cast<u64>(range.first) + range.count <= UINT32_MAX);
                const float weight = float(range.count) / float(range.first + range.count);
                const double expectedWeight = double(end - first) / double(end);
                assert(std::abs(weight - expectedWeight) <= expectedWeight * 2e-7);
            }
            assert(render::pathSampleBatch(total, batch, total, 0u, true).count == 0u);
        }
    }
    for (const u32 batch : {0u, 1u, 3u, 7u, 8u, 16u, UINT32_MAX}) {
        const auto unlimited = render::pathSampleBatch(UINT32_MAX, batch, 0u, UINT32_MAX, true);
        const auto realtime = render::pathSampleBatch(UINT32_MAX, batch, 64u, UINT32_MAX, false);
        assert(unlimited.saturated && !realtime.saturated && unlimited.count == std::clamp(batch, 1u, 16u));
        assert(unlimited.first == realtime.first && unlimited.count == realtime.count);
        assert(static_cast<u64>(unlimited.first) + unlimited.count <= UINT32_MAX);
    }
    // A 17-sample render with a short final dispatch must visit 0..16 once,
    // giving the last sample one seventeenth of the linear average.
    u32 done = 0;
    double average = 0.0;
    for (const u32 requested : {8u, 8u, 1u}) {
        const auto range = render::pathSampleBatch(done, requested, 17u, done + 7u, true);
        assert(range.first == done && range.count == requested);
        done += range.count;
        average = std::lerp(average, done == 17u ? 1.0 : 0.0, double(range.count) / done);
    }
    assert(done == 17u && average == 1.0 / 17.0);
    assert(render::addSampleCount(UINT32_MAX - 1u, 16u) == UINT32_MAX);
    assert(render::pendingSamplePercent(0x80000000u, UINT32_MAX) == 50u);
    assert(render::pendingSamplePercent(UINT32_MAX, UINT32_MAX) == 99u);
    assert(render::pendingSamplePercent(0u, 0u) == 0u);
    std::cout << "sizeof mesh, plant, stock, unite: " << sizeof(mesh) << ' ' << sizeof(plant)
              << ' ' << sizeof(stock) << ' ' << sizeof(cad::UniteParams) << '\n';
}
