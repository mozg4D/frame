#pragma once

#include "geometry/spline_authoring.hpp"

#include <optional>
#include <unordered_map>
#include <utility>

namespace frame::spline_authoring {

// Bevel and Outline edit by local IDs. Keep their order, sequence rules and
// conversion to the indexed cage in one place. Outline rebuilds its cells.
struct IdSegment {
    std::string id;
    std::string a;
    std::string b;
    Vec3d ha{};
    Vec3d hb{};
    std::string sequence;
    bool hasSoft = false;
    bool soft = false;
    bool hasBoundary = false;
    bool boundary = false;
    std::optional<f64> approxAngle;
};

struct IdSequence {
    std::string id;
    bool closed = false;
    std::string first;
    std::vector<std::string> segments;
};

struct IdLoopRef {
    std::string edge;
    bool reversed = false;
};

struct IdCell {
    std::vector<std::vector<IdLoopRef>> loops;
    u8   gridKind = 0;
    bool hasPlanar = false;
    bool planar = false;
};

struct IdCage {
    u16 version = 2;
    u32 nextId = 1;
    f64 approxAngle = 10.0;

    std::vector<std::string> vertOrder;
    std::unordered_map<std::string, Vec3d> vertices;

    std::vector<std::string> segOrder;
    std::unordered_map<std::string, IdSegment> segments;

    std::vector<IdSequence> sequences;
    std::unordered_map<std::string, std::pair<Vec3d, Vec3d>> freeHandles;

    bool hasSourceCells = false;
    std::vector<IdCell> sourceCells;

    std::string nextIdStr(char prefix) {
        return spline_authoring::nextBase36Id(nextId, prefix);
    }

    std::string addVertex(Vec3d p) {
        const std::string id = nextIdStr('v');
        vertOrder.push_back(id);
        vertices[id] = p;
        return id;
    }

    void setVertex(const std::string& id, Vec3d p) {
        if (!vertices.contains(id)) vertOrder.push_back(id);
        vertices[id] = p;
    }

    void deleteVertex(const std::string& id) {
        vertices.erase(id);
        freeHandles.erase(id);
    }

    std::string addSequence(bool closed = false) {
        IdSequence q{};
        q.id = nextIdStr('q');
        q.closed = closed;
        sequences.push_back(std::move(q));
        return sequences.back().id;
    }

    std::string addSegment(const std::string& seqId,
                           const std::string& a,
                           const std::string& b,
                           Vec3d ha = {},
                           Vec3d hb = {}) {
        IdSequence* seq = (!sequences.empty() && sequences.back().id == seqId) ? &sequences.back() : nullptr;
        if (!seq) {
            for (auto& q : sequences) {
                if (q.id == seqId) { seq = &q; break; }
            }
        }
        if (!seq) return {};
        const std::string sid = nextIdStr('s');
        IdSegment s{};
        s.id = sid;
        s.a = a;
        s.b = b;
        s.ha = ha;
        s.hb = hb;
        s.sequence = seqId;
        segOrder.push_back(sid);
        segments.emplace(sid, std::move(s));
        seq->segments.push_back(sid);
        if (seq->first.empty()) seq->first = a;
        return sid;
    }

    IdCage() = default;
    IdCage(const SplineCageData& src, bool includeCells);
    SplineCageData toIndexed() const;
    bool setSegmentsAsSequence(const std::vector<std::string>& ids, std::string* reason = nullptr);
};

} // namespace frame::spline_authoring
