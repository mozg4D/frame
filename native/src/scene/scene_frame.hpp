#pragma once

#include "core/math.hpp"
#include "editor/ungroup.hpp"

#include <algorithm>

namespace frame {

// One affine per slot. Authoring, composition and HASH use the same twelve
// millimetre coefficients as the browser. Geometry, cameras and rendering
// consume metre matrices by value. No second array or cache is involved.
class SceneFrame {
    editor::PackedFrame values_{1,0,0, 0,1,0, 0,0,1, 0,0,0};
    // Some native inputs lose a bit even before a user edits them. Retain
    // just those components in their original unit until they are replaced.
    u64 metreAxes_ = 0;

public:
    SceneFrame() = default;
    SceneFrame(const Mat4d& metres) : values_(metres.packedAffine()) {
        for (unsigned i = 0; i < 3; ++i) {
            auto& m = values_[9 + i];
            const auto mm = m * 1000.;
            if (mm * .001 == m) m = mm;
            else metreAxes_ |= 1ull << i;
        }
    }
    static SceneFrame fromMm(const editor::PackedFrame& mm) {
        SceneFrame frame;
        frame.values_ = mm;
        return frame;
    }
    static SceneFrame fromMm(const Mat4d& mm) {
        return fromMm(mm.packedAffine());
    }
    const editor::PackedFrame& rawValues() const noexcept { return values_; }
    u8 metreAxes() const noexcept { return static_cast<u8>(metreAxes_ & 7ull); }
    static SceneFrame fromRaw(const editor::PackedFrame& raw, u8 metreAxes) noexcept {
        SceneFrame frame;
        frame.values_ = raw;
        frame.metreAxes_ = metreAxes & 7u;
        return frame;
    }
    editor::PackedFrame packedMm() const {
        auto mm = values_;
        if (metreAxes_) for (unsigned i = 0; i < 3; ++i)
            if (metreAxes_ & (1ull << i)) mm[9 + i] *= 1000.;
        return mm;
    }
    // An edit on one axis must leave the other native components intact.
    SceneFrame updatedMm(const editor::PackedFrame& mm) const {
        auto result = fromMm(mm);
        if (metreAxes_) for (unsigned i = 0; i < 3; ++i) {
            if ((metreAxes_ & (1ull << i)) && mm[9 + i] == values_[9 + i] * 1000.) {
                result.values_[9 + i] = values_[9 + i];
                result.metreAxes_ |= 1ull << i;
            }
        }
        return result;
    }
    // Replace only the authored channels and preserve the representation of unkeyed axes.
    SceneFrame withComponents(const SceneFrame& source, unsigned axes, bool linear) const {
        auto result = *this;
        if (linear) std::copy_n(source.values_.begin(), 9, result.values_.begin());
        for (unsigned i = 0; i < 3; ++i)
            if (axes & (1u << i)) result.values_[9 + i] = source.values_[9 + i];
        const u64 mask = axes & 7u;
        result.metreAxes_ = (metreAxes_ & ~mask) | (source.metreAxes_ & mask);
        return result;
    }
    friend struct HistoryPositionOp;

    Mat4d millimetres() const { return Mat4d::unpackAffine(packedMm().data()); }
    Mat4d metres() const {
        auto m = Mat4d::unpackAffine(values_.data());
        for (unsigned i = 0; i < 3; ++i)
            if (!(metreAxes_ & (1ull << i))) m.m[12 + i] *= .001;
        return m;
    }
    static SceneFrame compose(const SceneFrame& parent, const SceneFrame& local) {
        SceneFrame out;
        if (!(parent.metreAxes_ | local.metreAxes_))
            Mat4d::mulAffineColumns<3>(parent.values_.data(), local.values_.data(), out.values_.data());
        else
            Mat4d::mulAffineColumns<3>(parent.packedMm().data(), local.packedMm().data(), out.values_.data());
        return out;
    }
    bool operator==(const SceneFrame&) const = default;
    bool finite() const {
        const auto ok = [](double x) { return std::isfinite(x); };
        if (!std::all_of(values_.begin(), values_.end(), ok)) return false;
        if (metreAxes_) {
            const auto mm = packedMm();
            if (!std::all_of(mm.begin(), mm.end(), ok)) return false;
        }
        return true;
    }
};

} // namespace frame
