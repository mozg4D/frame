#pragma once

#include "scene/animation_eval.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace frame::anim {

struct CurveBound {
    f64 lo = 0, hi = 1, span = 1;
    static CurveBound limits(f64 a, f64 b) {
        if (!(a <= b)) return {};
        return {a, b, b > a ? b - a : std::max(1., std::abs(a) * .1)};
    }
    f64 unit(f64 value) const {
        if (!std::isfinite(span)) return (value * .5 - lo * .5) / (hi * .5 - lo * .5);
        const f64 d = value - lo;
        return std::isfinite(d) ? d / span : value / span - lo / span;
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

    void normalizeAndTriangulate(u32 dimensions, std::span<const f64> keys);
};

// Refine one interval between consecutive authored keys, reusing the
// stack and the plot's normalization slots for temporary parameters.
void appendDependency(CurvePlot& plot, CurvePoint right, std::span<const SegmentHull> hulls,
                      const std::array<CurveBound, 3>& ranges, std::vector<CurvePoint>& pending);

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
    if (!readOnly) {
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    }

    CurvePlot plot;
    plot.points.reserve(frames.size());
    std::array<size_t, 3> cursor{};
    const auto evaluate = [&](CurvePoint& p) {
        const f64 f = p.frame;
        for (u32 i = 0; i < dimensions; ++i) {
            if (readOnly & (1u << i)) {
                const auto& keys = axes[i]->keys;
                auto& j = cursor[i];
                while (j < keys.size() && keys[j].frame < f) ++j;
                if (j == keys.size() || keys[j].frame != f) return false;
                p.value[i] = keys[j].value;
            } else {
                p.value[i] = axes[i]->evaluate(f);
            }
            if (!std::isfinite(p.value[i])) return false;
        }
        return true;
    };

    // Split only within a single authored segment on every axis. Dense
    // keys and read-only channels need no interpolation or extra storage.
    std::vector<CurvePoint> pending;
    std::array<CurveBound, 3> ranges;
    std::array<SegmentHull, 3> hulls;
    bool fitted = false;
    for (const f64 f : frames) {
        CurvePoint p{f};
        if (!evaluate(p)) continue;
        if (readOnly || plot.points.empty() ||
            !(std::floor(std::nextafter(f, plot.points.back().frame)) > plot.points.back().frame)) {
            plot.points.push_back(p);
            continue;
        }
        const f64 start = plot.points.back().frame;
        if (!fitted) {
            for (u32 i = 0; i < dimensions; ++i) {
                f64 lo = std::numeric_limits<f64>::infinity(), hi = -lo;
                axes[i]->extendValueBounds(lo, hi);
                ranges[i] = CurveBound::limits(lo, hi);
            }
            fitted = true;
        }
        for (u32 i = 0; i < dimensions; ++i) {
            const auto& keys = axes[i]->keys;
            auto& j = cursor[i];
            while (j + 1 < keys.size() && keys[j + 1].frame <= start) ++j;
            hulls[i] = j + 1 < keys.size() && keys[j].frame <= start ?
                axes[i]->dependencyHull(j) : SegmentHull{};
        }
        appendDependency(plot, p, {hulls.data(), dimensions}, ranges, pending);
    }
    plot.normalizeAndTriangulate(dimensions, plot.points.size() > frames.size() ? std::span{frames} : std::span<const f64>{});
    return plot;
}

} // namespace frame::anim
