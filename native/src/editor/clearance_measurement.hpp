#pragma once

#include "editor/command_reply.hpp"
#include "geometry/clearance_kernel.hpp"

namespace frame::editor {

struct MeasuredPart : clearance::ProjectionInterval {
    std::vector<clearance::ClearanceMesh> meshes;
    u64 vertices = 0;
    bool conservative = false;

    // Indices borrow the native mesh or the incoming readback packet until measureGap returns.
    // A GPU-reduced projection has already included all visible vertices.
    void appendSurface(std::string id, const void* positions, u32 vertexCount,
                       const void* indices, u32 indexCount, const Mat4d& world,
                       f64 coordScale, const Vec3d* projectAlong) {
        const auto& placed = meshes.emplace_back(clearance::buildClearanceMesh(
            std::move(id), positions, vertexCount, indices, indexCount, world, coordScale));
        if (projectAlong) project(placed.vertices, *projectAlong);
    }
};

enum class MissingPart { None, From, To };
template<class T> struct Measurement {
    T fields;
    MissingPart missing = MissingPart::None;
};

// Host root IDs stay in their original runtime. The browser attaches them on return.
template<class Record, class Identify>
auto measureGap(const clearance::ClearanceQueryPlan& plan, const MeasuredPart& a, const MeasuredPart& b,
                Record out, Identify identify) {
    using Result = Measurement<decltype(out.finish())>;
    const bool hasDir = plan.hasDirection;
    const bool wantSweep = plan.wantSweep;
    const bool wantDeviation = plan.resolvedMode == clearance::QueryMode::Deviation;
    const bool nearestRequested = plan.resolvedMode != clearance::QueryMode::Projection && !wantDeviation;
    const auto& axisDir = plan.projectionDirection;
    if (hasDir && (a.empty() || b.empty()))
        return Result{{}, a.empty() ? MissingPart::From : MissingPart::To};

    clearance::Nearest nearest;
    auto& closest = nearest.closest;
    clearance::SweptClearanceResult swept;
    clearance::SurfaceDeviationResult deviation;
    if (wantSweep) {
        swept = clearance::computeSweptClearance(a.meshes, b.meshes, plan, nearestRequested ? &nearest : nullptr);
    } else if (nearestRequested && !a.meshes.empty() && !b.meshes.empty()) {
        closest = clearance::computeClosestPoints(a.meshes, b.meshes, {}, &plan.excludedIds, &plan.excludedPairs,
                                                   &nearest.checked, &nearest.excluded, plan.excludeSelf);
    }
    if (wantDeviation && !a.meshes.empty() && !b.meshes.empty()) {
        deviation = clearance::computeSurfaceDeviation(a.meshes, b.meshes, &plan.excludedIds, &plan.excludedPairs,
                                                       plan.excludeSelf, plan.hasDeviationTolerance,
                                                       plan.deviationTolerance);
    }

    // Only reported hits need wire IDs. Keep labels alive through the borrowed tape's finish().
    struct Labels { std::string from, to; } closestIds, contactIds, minimumIds, deviationIds;
    const auto writeIds = [&](auto& row, size_t from, size_t to, Labels& labels,
                              std::string_view keyA, std::string_view keyB) {
        const auto& idA = a.meshes[from].id;
        const auto& idB = b.meshes[to].id;
        const auto label = [](std::string& out, const std::string& id, size_t i) {
            const auto index = std::to_string(i);
            out.reserve(id.size() + 1 + index.size());
            out.assign(id).append("#").append(index);
        };
        label(labels.from, idA, from);
        label(labels.to, idB, to);
        row.field("fromId", idA);
        row.field("toId", idB);
        row.field(keyA, labels.from);
        row.field(keyB, labels.to);
    };
    const auto xyz = [](Vec3d p) { return std::array{p.x, p.y, p.z}; };
    const auto part = [&](std::string_view key, const MeasuredPart& set, bool first) {
        out.record(key, 5, [&](auto& row) {
            identify(row, first);
            if (hasDir) {
                row.field("min", set.min);
                row.field("max", set.max);
            }
            row.field("conservative", set.conservative);
        });
    };
    out.field("units", "mm");
    if (hasDir) out.numbers("direction", xyz(axisDir));
    part("from", a, true);
    part("to", b, false);
    if (hasDir) {
        const auto projected = clearance::measureProjection(a, b);
        out.field("gap", projected.gap);
        out.field("reverseGap", projected.reverseGap);
        out.field("projectionOverlap", projected.projectionOverlap);
        out.field("signedGapMm", projected.gap);
        out.field("signedGapMeters", projected.signedGapMeters);
        out.field("overlap", projected.overlap);
        out.numbers("intervalA", std::array{a.min, a.max});
        out.numbers("intervalB", std::array{b.min, b.max});
    }
    if (closest.valid) {
        out.field("distance", closest.distance);
        out.field("distanceMm", closest.distance);
        out.field("distanceMeters", closest.distance * 0.001);
        out.record("closest", 10, [&](auto& row) {
            row.field("distance", closest.distance);
            row.field("intersecting", closest.intersecting);
            row.numbers("pointA", xyz(closest.pointA));
            row.numbers("pointB", xyz(closest.pointB));
            writeIds(row, closest.occurrenceA, closest.occurrenceB, closestIds, "occurrenceA", "occurrenceB");
            row.field("pairsChecked", nearest.checked);
            row.field("excludedPairs", nearest.excluded);
        });
        out.numbers("a", xyz(closest.pointA * 0.001));
        out.numbers("b", xyz(closest.pointB * 0.001));
    }
    if (wantSweep) {
        constexpr bool supportsValueArray = requires(Record& r, reply::Value v) {
            r.field(std::string_view{}, std::move(v));
        };
        const bool emitContacts = (plan.maxContacts > 1u) && supportsValueArray;
        const size_t sweepFields = 9u + (plan.hasSweepDirection ? 1u : 0u) + (emitContacts ? 1u : 0u);
        out.record("sweep", sweepFields, [&](auto& row) {
            row.field("valid", swept.valid);
            row.field("clear", swept.clear);
            if (plan.hasSweepDirection) row.numbers("direction", xyz(plan.direction));
            row.field("travelMin", swept.travelMin);
            row.field("travelMax", swept.travelMax);
            row.field("clearanceMargin", swept.clearanceMargin);
            row.field("pairsChecked", swept.pairsChecked);
            row.field("excludedPairs", swept.excludedPairs);
            const auto contact = [&](std::string_view key, const clearance::SweptContact& c, Labels& labels) {
                if (!c.hit) return row.field(key, nullptr);
                row.record(key, 10, [&](auto& hit) {
                    hit.field("hit", true);
                    hit.field("intersecting", c.intersecting);
                    hit.field("travel", c.travel);
                    hit.field("distance", c.distance);
                    hit.numbers("pointA", xyz(c.pointA));
                    hit.numbers("pointB", xyz(c.pointB));
                    writeIds(hit, c.fromOccurrence, c.toOccurrence, labels, "fromOccurrence", "toOccurrence");
                });
            };
            contact("firstContact", swept.firstContact, contactIds);
            contact("minClearance", swept.minClearance, minimumIds);
            if constexpr (supportsValueArray) {
                if (plan.maxContacts > 1u) {
                    auto contacts = reply::array(swept.contacts.size());
                    for (const auto& c : swept.contacts) {
                        reply::Record item(10);
                        Labels itemIds;
                        item.field("hit", c.hit);
                        item.field("intersecting", c.intersecting);
                        item.field("travel", c.travel);
                        item.field("distance", c.distance);
                        item.numbers("pointA", xyz(c.pointA));
                        item.numbers("pointB", xyz(c.pointB));
                        writeIds(item, c.fromOccurrence, c.toOccurrence, itemIds, "fromOccurrence", "toOccurrence");
                        reply::item(contacts, item.finish());
                    }
                    row.field("contacts", std::move(contacts));
                }
            }
        });
    }
    if (wantDeviation) {
        const size_t devFields = 13u + (plan.hasDeviationTolerance ? 2u : 0u);
        out.record("deviation", devFields, [&](auto& row) {
            row.field("valid", deviation.valid);
            row.field("maxDeviationMm", deviation.maxDeviationMm);
            row.field("meanDeviationMm", deviation.meanDeviationMm);
            row.field("rmsDeviationMm", deviation.rmsDeviationMm);
            row.field("forwardMaxMm", deviation.forwardMaxMm);
            row.field("reverseMaxMm", deviation.reverseMaxMm);
            row.field("sampleCount", deviation.sampleCount);
            if (deviation.valid) {
                row.numbers("pointA", xyz(deviation.pointA));
                row.numbers("pointB", xyz(deviation.pointB));
                writeIds(row, deviation.fromOccurrence, deviation.toOccurrence, deviationIds,
                         "occurrenceA", "occurrenceB");
            } else {
                row.field("pointA", nullptr);
                row.field("pointB", nullptr);
                row.field("fromId", nullptr);
                row.field("toId", nullptr);
                row.field("occurrenceA", nullptr);
                row.field("occurrenceB", nullptr);
            }
            if (plan.hasDeviationTolerance) {
                row.field("toleranceMm", plan.deviationTolerance);
                row.field("withinTolerance", deviation.valid && deviation.withinTolerance);
            }
        });
    }
    out.field("verticesA", a.vertices);
    out.field("verticesB", b.vertices);
    return Result{out.finish()};
}

} // namespace frame::editor
