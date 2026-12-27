#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frame::anim {

struct CurveBound {
    f64 lo = 0, hi = 1, span = 1;
    f64 unit(f64 value) const {
        return std::isfinite(span) ? (value - lo) / span
                                   : (value * .5 - lo * .5) / (hi * .5 - lo * .5);
    }
};

struct CurvePoint {
    f64 frame;
    std::array<f64, 3> value{}, unit{};
};

struct CurveTriangle { u32 a, b, c; };

struct CurvePlot {
    std::array<CurveBound, 3> bounds{};
    std::vector<CurvePoint> points;
    std::vector<CurveTriangle> triangles;

    void normalizeAndTriangulate(u32 dimensions);
};

// Both AnimationTrack and the packed WASM axis expose sorted keys and evaluate().
// Keep the host's interpolation semantics without copying native keyframes.
template<class Track>
CurvePlot curvesDependency(const Track& x, const Track& y, const Track* z = nullptr, u32 readOnly = 0) {
    const Track* axes[] = {&x, &y, z};
    const u32 dimensions = z ? 3 : 2;
    std::vector<f64> frames;
    for (u32 i = 0; i < dimensions; ++i) {
        // A readout can only be sampled at its own keys. Start with one such
        // timeline and intersect the other readouts when collecting values.
        if (readOnly && !(readOnly & (1u << i))) continue;
        for (const auto& key : axes[i]->keys) frames.push_back(key.frame);
        if (readOnly) break;
    }
    if (!readOnly && !frames.empty()) {
        const auto [minIt, maxIt] = std::minmax_element(frames.begin(), frames.end());
        const f64 lo = *minIt, hi = *maxIt;
        if (hi > lo) {
            const f64 step = std::max(1., std::ceil((hi - lo) / 200.));
            for (f64 f = std::ceil(lo); f <= hi; f += step) {
                frames.push_back(f);
                if (f + step <= f) break; // Large frame values can absorb a unit increment.
            }
        }
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    }

    CurvePlot plot;
    plot.points.reserve(frames.size());
    for (const f64 f : frames) {
        CurvePoint p{f};
        bool valid = true;
        for (u32 i = 0; i < dimensions; ++i) {
            if (readOnly & (1u << i)) {
                const auto& keys = axes[i]->keys;
                const auto it = std::lower_bound(keys.begin(), keys.end(), f,
                    [](const auto& key, f64 t) { return key.frame < t; });
                if (it == keys.end() || it->frame != f) { valid = false; break; }
                p.value[i] = it->value;
            } else {
                p.value[i] = axes[i]->evaluate(f);
            }
            if (!std::isfinite(p.value[i])) { valid = false; break; }
        }
        if (valid) plot.points.push_back(p);
    }
    plot.normalizeAndTriangulate(dimensions);
    return plot;
}

} // namespace frame::anim
