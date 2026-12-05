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
                if (rhs == 0.0) return false;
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

    struct Candidate {
        EntityId id;
        u32      occKey;
        u32      meshIndex;
        Mat4d    world;
        f64      sphereT;
        bool     transparent;
    };
    std::vector<Candidate> cands;
    cands.reserve(64);

    auto isMatTransparent = [&](u32 matId, u8 matType, u32 rgba8) -> bool {
        if (matId < scene.materials().size()) {
            const auto& m = scene.materials()[matId];
            if (m.opac > 0.5 || m.alphaMode == 3u) return true;
        }
        return matType == 1u || ((rgba8 >> 24u) & 0xFFu) < 254u;
    };

    auto intersectRayAabbLocal = [](Vec3d ro, Vec3d rd, const Aabb3f& b) -> bool {
        f64 tMin = -1e30, tMax = 1e30;
        const f64 bmin[3] = {b.min.x, b.min.y, b.min.z};
        const f64 bmax[3] = {b.max.x, b.max.y, b.max.z};
        const f64 o[3]    = {ro.x, ro.y, ro.z};
        const f64 d[3]    = {rd.x, rd.y, rd.z};
        for (int a = 0; a < 3; ++a) {
            if (std::abs(d[a]) < 1e-12) {
                if (o[a] < bmin[a] || o[a] > bmax[a]) return false;
            } else {
                const f64 invD = 1.0 / d[a];
                f64 t0 = (bmin[a] - o[a]) * invD;
                f64 t1 = (bmax[a] - o[a]) * invD;
                if (t0 > t1) std::swap(t0, t1);
                tMin = std::max(tMin, t0);
                tMax = std::min(tMax, t1);
                if (tMax < tMin) return false;
            }
        }
        return tMax >= 0.0;
    };

    const auto& matIds   = scene.materialIds();
    const auto& matTypes = scene.matTypes();
    const auto& colors   = scene.colors();

    if (scene.hasActiveGenerators() && !scene.lastEvaluatedOccurrences().empty()) {
        const auto& occs = scene.lastEvaluatedOccurrences();
        for (u32 oi = 0; oi < static_cast<u32>(occs.size()); ++oi) {
            const auto& occ = occs[oi];
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex == kInvalidU32) continue;
            const BoundingSphere4f& ls = occ.localSphere;
            const Vec3d wc = occ.world.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * occ.world.maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                const EntityId pickId = (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid())
                                            ? occ.symmetrySourceId
                                            : occ.ownerId;
                const bool transp = isMatTransparent(occ.materialId, occ.matType, occ.colorRgba8);
                cands.push_back({pickId, oi + 1u, occ.meshIndex, occ.world, t, transp});
            }
        }
    } else {
        for (u32 i = 0; i < n; ++i) {
            if (!scene.isSlotVisibleEffective(i)) continue;
            if (mIdxs[i] == kInvalidU32) continue;
            const BoundingSphere4f& ls = spheres[i];
            const Vec3d wc = worlds[i].transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * worlds[i].maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                const bool transp = isMatTransparent(matIds[i], matTypes[i], colors[i]);
                cands.push_back({ids[i], i + 1u, mIdxs[i], worlds[i], t, transp});
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return a.sphereT < b.sphereT;
    });

    struct LayerHit {
        EntityId id;
        u32      occKey;
        f64      distance;
        bool     transparent;
    };
    std::vector<LayerHit> hits;
    hits.reserve(std::min<size_t>(cands.size(), maxResults));

    // Exact narrow-phase ray-triangle test across all nearby candidates (AABB broad-phase, zero 300k tri cap!)
    const size_t limit = std::min<size_t>(cands.size(), 512);
    for (size_t k = 0; k < limit; ++k) {
        const u32 mIdx = cands[k].meshIndex;
        if (mIdx >= meshes.size()) {
            hits.push_back({cands[k].id, cands[k].occKey, cands[k].sphereT, cands[k].transparent});
            continue;
        }
        const CanonicalMesh& cm = meshes[mIdx];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const Mat4d invW = Mat4d::inverseAffine(cands[k].world);
        const Vec3d roL  = invW.transformPoint(rayOriginWorld);
        const Vec3d rdL  = invW.transformVector(rayDirWorld);
        const f64 rdLen  = length(rdL);
        if (rdLen < 1e-12) continue;
        const Vec3d rdUnit = rdL * (1.0 / rdLen);

        if (!intersectRayAabbLocal(roL, rdUnit, cm.bounds)) continue;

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
            if (worldT > 0.0) hits.push_back({cands[k].id, cands[k].occKey, worldT, cands[k].transparent});
        }
    }

    std::sort(hits.begin(), hits.end(), [](const LayerHit& a, const LayerHit& b) {
        if (std::abs(a.distance - b.distance) > 1e-5) return a.distance < b.distance;
        // At equal depth, prefer opaque layer first, then stable occurrence key
        if (a.transparent != b.transparent) return !a.transparent;
        return a.occKey < b.occKey;
    });

    // Deduplicate identical occurrence hits (preserving distinct Symmetry/Cloner occurrences at different depths!)
    std::vector<RayPickHit> uniqueHits;
    uniqueHits.reserve(std::min<size_t>(hits.size(), maxResults));
    for (const auto& h : hits) {
        if (uniqueHits.size() >= maxResults) break;
        const bool dupSameDepth = std::find_if(uniqueHits.begin(), uniqueHits.end(), [&](const RayPickHit& u) {
            return u.id == h.id && std::abs(u.distance - h.distance) <= 1e-4;
        }) != uniqueHits.end();
        if (!dupSameDepth) {
            uniqueHits.push_back({h.id, h.distance});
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
    auto vecEq = [](const Vec3d& a, const Vec3d& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    const CameraPoseSnapshot curPose = cam.capturePose();
    const Vec3d curEye = cam.positionWorld();
    const f32 curFovY = cam.fovYRad();
    const auto curSelection = scene.selectedEntities();

    const bool cameraSame =
        hasLastClick_ &&
        curPose.kind == lastCamPose_.kind &&
        vecEq(curPose.target, lastCamPose_.target) &&
        vecEq(curEye, lastCamEye_) &&
        curPose.yaw == lastCamPose_.yaw &&
        curPose.pitch == lastCamPose_.pitch &&
        curPose.roll == lastCamPose_.roll &&
        curPose.distance == lastCamPose_.distance &&
        curPose.orthoHalfHeight == lastCamPose_.orthoHalfHeight &&
        curFovY == lastCamFovY_ &&
        viewW == lastViewW_ &&
        viewH == lastViewH_;

    const bool sceneSame =
        hasLastClick_ &&
        scene.structureRevision() == lastStructureRev_ &&
        scene.transformRevision() == lastTransformRev_ &&
        scene.visibilityRevision() == lastVisibilityRev_ &&
        scene.documentGeneration() == lastDocumentGen_;

    const bool selectionSame =
        hasLastClick_ &&
        (curSelection == lastSelection_ ||
         (lastReturned_.isValid() && curSelection.size() == 1 && curSelection[0] == lastReturned_));

    const f32 dx = mouseX - lastX_;
    const f32 dy = mouseY - lastY_;
    const bool sameSpot =
        hasLastClick_ &&
        cameraSame &&
        sceneSame &&
        selectionSame &&
        (dx * dx + dy * dy <= 64.0f);

    if (sameSpot && stack_.size() > 1) {
        stackIndex_ = (stackIndex_ + 1) % stack_.size();
        const EntityId next = stack_[stackIndex_];
        if (scene.isAlive(next)) {
            lastSelection_ = curSelection;
            lastReturned_  = next;
            return next;
        }
    }

    auto saveContext = [&]() {
        lastCamPose_       = curPose;
        lastCamEye_        = curEye;
        lastCamFovY_       = curFovY;
        lastViewW_         = viewW;
        lastViewH_         = viewH;
        lastStructureRev_  = scene.structureRevision();
        lastTransformRev_  = scene.transformRevision();
        lastVisibilityRev_ = scene.visibilityRevision();
        lastDocumentGen_   = scene.documentGeneration();
        lastSelection_     = curSelection;
    };

    if (sameSpot) {
        // Keep initial click anchor (lastX_, lastY_) intact while building stacked hits!
        saveContext();
        stack_.clear();
        stackIndex_ = 0;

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
            lastReturned_ = stack_[stackIndex_];
            return lastReturned_;
        }
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            if (stack_.empty()) stack_.push_back(gpuFrontHit);
            lastReturned_ = gpuFrontHit;
            return gpuFrontHit;
        }
        hasLastClick_ = false;
        lastReturned_ = EntityId::invalid();
        return EntityId::invalid();
    }

    // Fresh spot (or invalidated by camera / scene / selection change): restart stack at new anchor
    stack_.clear();
    stackIndex_ = 0;
    if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
        lastX_        = mouseX;
        lastY_        = mouseY;
        hasLastClick_ = true;
        saveContext();
        stack_.push_back(gpuFrontHit);
        lastReturned_ = gpuFrontHit;
        return gpuFrontHit;
    }
    hasLastClick_ = false;
    lastSelection_.clear();
    lastReturned_ = EntityId::invalid();
    return EntityId::invalid();
}

bool parseFiniteExpression(std::string_view input, f64& outValue) {
    if (input.empty() || input.size() > 256) return false;

    // Normalize UTF-8 Unicode digits (Fullwidth 0-9, Arabic-Indic, Eastern Arabic/Persian),
    // Unicode minus/en-dash/multiply/divide, fullwidth operators, and scalar decimal comma -> ASCII!
    std::string norm;
    norm.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const u8 b0 = static_cast<u8>(input[i]);
        if (b0 < 128) {
            norm.push_back(b0 == ',' ? '.' : static_cast<char>(b0));
            continue;
        }
        // 2-byte UTF-8 sequences
        if ((b0 & 0xE0u) == 0xC0u && i + 1 < input.size()) {
            const u8 b1 = static_cast<u8>(input[i + 1]);
            if (b0 == 0xD9 && b1 >= 0xA0 && b1 <= 0xA9) { // Arabic-Indic digits U+0660..U+0669
                norm.push_back(static_cast<char>('0' + (b1 - 0xA0)));
                i += 1;
                continue;
            }
            if (b0 == 0xDB && b1 >= 0xB0 && b1 <= 0xB9) { // Eastern Arabic / Persian digits U+06F0..U+06F9
                norm.push_back(static_cast<char>('0' + (b1 - 0xB0)));
                i += 1;
                continue;
            }
            if (b0 == 0xC3 && b1 == 0x97) { norm.push_back('*'); i += 1; continue; } // × U+00D7
            if (b0 == 0xC3 && b1 == 0xB7) { norm.push_back('/'); i += 1; continue; } // ÷ U+00F7
            if (b0 == 0xC2 && b1 == 0xA0) { norm.push_back(' '); i += 1; continue; } // NBSP U+00A0
            return false;
        }
        // 3-byte UTF-8 sequences
        if ((b0 & 0xF0u) == 0xE0u && i + 2 < input.size()) {
            const u8 b1 = static_cast<u8>(input[i + 1]);
            const u8 b2 = static_cast<u8>(input[i + 2]);
            if (b0 == 0xE2 && b1 == 0x88 && b2 == 0x92) { norm.push_back('-'); i += 2; continue; } // − U+2212
            if (b0 == 0xE2 && b1 == 0x80 && (b2 == 0x93 || b2 == 0x94)) { norm.push_back('-'); i += 2; continue; } // –/—
            if (b0 == 0xEF && b1 == 0xBC) {
                if (b2 >= 0x90 && b2 <= 0x99) { // Fullwidth digits U+FF10..U+FF19
                    norm.push_back(static_cast<char>('0' + (b2 - 0x90)));
                    i += 2;
                    continue;
                }
                if (b2 == 0x8C || b2 == 0x8E) { norm.push_back('.'); i += 2; continue; } // ， / ．
                if (b2 == 0x8B) { norm.push_back('+'); i += 2; continue; } // ＋
                if (b2 == 0x8D) { norm.push_back('-'); i += 2; continue; } // －
                if (b2 == 0x8A) { norm.push_back('*'); i += 2; continue; } // ＊
                if (b2 == 0x8F) { norm.push_back('/'); i += 2; continue; } // ／
                if (b2 == 0x88) { norm.push_back('('); i += 2; continue; } // （
                if (b2 == 0x89) { norm.push_back(')'); i += 2; continue; } // ）
            }
            return false;
        }
        return false;
    }

    ExprParser parser(std::move(norm));
    return parser.parse(outValue);
}

} // namespace frame::editor
