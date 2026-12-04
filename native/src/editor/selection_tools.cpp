#include "editor/selection_tools.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

namespace frame::editor {

namespace {

bool intersectRaySphere(Vec3d ro, Vec3d rd, Vec3d center, f64 radius, f64& outT) {
    const Vec3d oc = ro - center;
    const f64 b = dot(oc, rd);
    const f64 c = dot(oc, oc) - radius * radius;
    const f64 disc = b * b - c;
    if (disc < 0.0) return false;
    const f64 s = std::sqrt(disc);
    f64 t = -b - s;
    if (t < 0.0) t = -b + s;
    if (t < 0.0) return false;
    outT = t;
    return true;
}

bool intersectRayTriangle(Vec3d ro, Vec3d rd, Vec3d v0, Vec3d v1, Vec3d v2, f64& outT) {
    const Vec3d e1 = v1 - v0;
    const Vec3d e2 = v2 - v0;
    const Vec3d p  = cross(rd, e2);
    const f64 det  = dot(e1, p);
    if (std::abs(det) < 1e-12) return false;
    const f64 invDet = 1.0 / det;
    const Vec3d s = ro - v0;
    const f64 u = dot(s, p) * invDet;
    if (u < 0.0 || u > 1.0) return false;
    const Vec3d q = cross(s, e1);
    const f64 v = dot(rd, q) * invDet;
    if (v < 0.0 || u + v > 1.0) return false;
    const f64 t = dot(e2, q) * invDet;
    if (t <= 1e-7) return false;
    outT = t;
    return true;
}

// Recursive-descent arithmetic expression parser
class ExprParser {
public:
    explicit ExprParser(std::string s) : s_(std::move(s)) {}

    bool parse(f64& out) {
        pos_ = 0;
        depth_ = 0;
        f64 val = 0.0;
        if (!parseAddSub(val)) return false;
        skipWs();
        if (pos_ != s_.size() || !std::isfinite(val)) return false;
        out = val;
        return true;
    }

private:
    void skipWs() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool parseAddSub(f64& out) {
        if (!parseMulDiv(out)) return false;
        while (true) {
            skipWs();
            if (pos_ >= s_.size()) break;
            const char c = s_[pos_];
            if (c != '+' && c != '-') break;
            ++pos_;
            f64 rhs = 0.0;
            if (!parseMulDiv(rhs)) return false;
            out = (c == '+') ? (out + rhs) : (out - rhs);
            if (!std::isfinite(out)) return false;
        }
        return true;
    }

    bool parseMulDiv(f64& out) {
        if (!parseUnary(out)) return false;
        while (true) {
            skipWs();
            if (pos_ >= s_.size()) break;
            const char c = s_[pos_];
            if (c != '*' && c != '/') break;
            ++pos_;
            f64 rhs = 0.0;
            if (!parseUnary(rhs)) return false;
            if (c == '*') out *= rhs;
            else {
                if (std::abs(rhs) < 1e-300) return false;
                out /= rhs;
            }
            if (!std::isfinite(out)) return false;
        }
        return true;
    }

    bool parseUnary(f64& out) {
        skipWs();
        if (++depth_ > 32) return false;
        bool ok = false;
        if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
            const char op = s_[pos_++];
            ok = parseUnary(out);
            if (ok && op == '-') out = -out;
        } else {
            ok = parsePrimary(out);
        }
        --depth_;
        return ok;
    }

    bool parsePrimary(f64& out) {
        skipWs();
        if (pos_ >= s_.size()) return false;
        if (s_[pos_] == '(') {
            ++pos_;
            if (!parseAddSub(out)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ')') return false;
            ++pos_;
            return true;
        }
        // Parse finite floating-point literal
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        const f64 val = std::strtod(start, &end);
        if (end == start || !std::isfinite(val)) return false;
        pos_ = static_cast<size_t>(end - s_.c_str());
        out = val;
        return true;
    }

    std::string s_;
    size_t      pos_   = 0;
    int         depth_ = 0;
};

} // namespace

std::vector<RayPickHit> rayPickAllEntities(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           Vec3d rayOriginWorld,
                                           Vec3d rayDirWorld,
                                           u32 maxResults) {
    const u32 n = scene.count();
    const auto& ids     = scene.entityIds();
    const auto& worlds  = scene.worldTransforms();
    const auto& spheres = scene.localSpheres();
    const auto& mIdxs   = scene.meshIndices();
    const auto& flags   = scene.flags();

    struct Candidate {
        EntityId id;
        u32      meshIndex;
        Mat4d    world;
        f64      sphereT;
    };
    std::vector<Candidate> cands;
    cands.reserve(64);

    if (scene.hasActiveGenerators() && !scene.lastEvaluatedOccurrences().empty()) {
        for (const auto& occ : scene.lastEvaluatedOccurrences()) {
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex == kInvalidU32) continue;
            const BoundingSphere4f& ls = occ.localSphere;
            const Vec3d wc = occ.world.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * occ.world.maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                const EntityId pickId = (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid())
                                            ? occ.symmetrySourceId
                                            : occ.ownerId;
                cands.push_back({pickId, occ.meshIndex, occ.world, t});
            }
        }
    } else {
        for (u32 i = 0; i < n; ++i) {
            if ((flags[i] & kEntityVisible) == 0) continue;
            if (mIdxs[i] == kInvalidU32) continue;
            const BoundingSphere4f& ls = spheres[i];
            const Vec3d wc = worlds[i].transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * worlds[i].maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                cands.push_back({ids[i], mIdxs[i], worlds[i], t});
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return a.sphereT < b.sphereT;
    });

    std::vector<RayPickHit> hits;
    hits.reserve(std::min<size_t>(cands.size(), maxResults));

    // Exact narrow-phase ray-triangle test on up to 256 nearest sphere candidates
    const size_t limit = std::min<size_t>(cands.size(), 256);
    for (size_t k = 0; k < limit && hits.size() < maxResults; ++k) {
        const u32 mIdx = cands[k].meshIndex;
        if (mIdx >= meshes.size() || meshes[mIdx].indices.size() > 300000) {
            hits.push_back({cands[k].id, cands[k].sphereT});
            continue;
        }
        const CanonicalMesh& cm = meshes[mIdx];
        const Mat4d invW = Mat4d::inverseAffine(cands[k].world);
        const Vec3d roL  = invW.transformPoint(rayOriginWorld);
        const Vec3d rdL  = invW.transformVector(rayDirWorld);
        const f64 rdLen  = length(rdL);
        if (rdLen < 1e-12) continue;
        const Vec3d rdUnit = rdL * (1.0 / rdLen);

        f64 bestLocalT = 1e30;
        bool anyTri = false;
        const size_t triCount = cm.indices.size() / 3;
        for (size_t t = 0; t < triCount; ++t) {
            const Vec3f& p0 = cm.positions[cm.indices[t * 3 + 0]];
            const Vec3f& p1 = cm.positions[cm.indices[t * 3 + 1]];
            const Vec3f& p2 = cm.positions[cm.indices[t * 3 + 2]];
            f64 hitT = 0.0;
            if (intersectRayTriangle(roL, rdUnit, {p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, hitT)) {
                if (hitT < bestLocalT) {
                    bestLocalT = hitT;
                    anyTri = true;
                }
            }
        }
        if (anyTri) {
            const Vec3d hitWorld = cands[k].world.transformPoint(roL + rdUnit * bestLocalT);
            const f64 worldT = dot(hitWorld - rayOriginWorld, rayDirWorld);
            if (worldT > 0.0) hits.push_back({cands[k].id, worldT});
        }
    }

    std::sort(hits.begin(), hits.end(), [](const RayPickHit& a, const RayPickHit& b) {
        return a.distance < b.distance;
    });
    // Deduplicate same entity (keep nearest surface hit so transparent rear faces are skipped cleanly!)
    std::vector<RayPickHit> uniqueHits;
    uniqueHits.reserve(hits.size());
    for (const auto& h : hits) {
        if (std::find_if(uniqueHits.begin(), uniqueHits.end(), [&](const RayPickHit& u) { return u.id == h.id; }) == uniqueHits.end()) {
            uniqueHits.push_back(h);
        }
    }
    return uniqueHits;
}

EntityId ClickStackPicker::resolveClick(const SceneStore& scene,
                                        std::span<const CanonicalMesh> meshes,
                                        const ViewportCamera& cam,
                                        u32 viewW,
                                        u32 viewH,
                                        f32 mouseX,
                                        f32 mouseY,
                                        EntityId gpuFrontHit) {
    const bool sameSpot = hasLastClick_ &&
                          (std::abs(mouseX - lastX_) <= 8.0f) &&
                          (std::abs(mouseY - lastY_) <= 8.0f);

    if (sameSpot && stack_.size() > 1) {
        stackIndex_ = (stackIndex_ + 1) % stack_.size();
        const EntityId next = stack_[stackIndex_];
        if (scene.isAlive(next)) return next;
    }

    // Fresh spot (or first repeated click): build stacked hits along the ray
    lastX_ = mouseX;
    lastY_ = mouseY;
    hasLastClick_ = true;
    stack_.clear();
    stackIndex_ = 0;

    if (sameSpot) {
        Vec3d ro{}, rd{};
        cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, ro, rd);
        const auto all = rayPickAllEntities(scene, meshes, ro, rd, 32);
        for (const auto& h : all) stack_.push_back(h.id);
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            if (std::find(stack_.begin(), stack_.end(), gpuFrontHit) == stack_.end()) {
                stack_.insert(stack_.begin(), gpuFrontHit);
            }
        }
        if (stack_.size() > 1) {
            // Advance past front hit onto the next occluded/transparent layer!
            if (stack_[0] == gpuFrontHit) stackIndex_ = 1;
            return stack_[stackIndex_];
        }
    }

    if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
        stack_.push_back(gpuFrontHit);
        return gpuFrontHit;
    }
    return EntityId::invalid();
}

bool parseFiniteExpression(std::string_view input, f64& outValue) {
    if (input.empty() || input.size() > 128) return false;

    // Normalize UTF-8 Unicode minus (U+2212: E2 88 92) -> '-', decimal comma ',' -> '.'
    std::string norm;
    norm.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const u8 b = static_cast<u8>(input[i]);
        if (b == 0xE2 && i + 2 < input.size() &&
            static_cast<u8>(input[i + 1]) == 0x88 &&
            static_cast<u8>(input[i + 2]) == 0x92) {
            norm.push_back('-');
            i += 2;
        } else if (b == ',') {
            norm.push_back('.');
        } else if (b < 128) {
            norm.push_back(static_cast<char>(b));
        } else {
            return false;
        }
    }

    ExprParser parser(std::move(norm));
    return parser.parse(outValue);
}

} // namespace frame::editor
