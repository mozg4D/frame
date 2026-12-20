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

// Recursive-descent arithmetic expression parser matching HTML numericExpressionValue (pi/e/tau/phi, ^/**, %, trig/math fns)
class ExprParser {
public:
    enum class TokKind : u8 { Number, Ident, Op, Eof };
    struct Tok {
        TokKind     kind = TokKind::Eof;
        f64         num  = 0.0;
        std::string text;
    };

    explicit ExprParser(std::string s) : raw_(std::move(s)) {}

    bool parse(f64& out) {
        if (!tokenize()) return false;
        pos_   = 0;
        depth_ = 0;
        f64 val = 0.0;
        if (!parseAddSub(val)) return false;
        if (tokens_[pos_].kind != TokKind::Eof || !std::isfinite(val)) return false;
        out = val;
        return true;
    }

private:
    bool tokenize() {
        tokens_.clear();
        std::vector<bool> parenIsFunc;
        size_t i = 0;
        while (i < raw_.size() && std::isspace(static_cast<unsigned char>(raw_[i]))) ++i;
        if (i < raw_.size() && raw_[i] == '=') {
            ++i;
            while (i < raw_.size() && std::isspace(static_cast<unsigned char>(raw_[i]))) ++i;
        }
        if (i >= raw_.size()) return false;

        while (i < raw_.size()) {
            const char c = raw_[i];
            if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }

            const bool isDigitStart = std::isdigit(static_cast<unsigned char>(c)) ||
                                      (c == '.' && i + 1 < raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[i + 1])));
            if (isDigitStart) {
                const bool inFunc = !parenIsFunc.empty() && parenIsFunc.back();
                std::string numStr;
                bool sawDot = false;
                while (i < raw_.size()) {
                    const char ch = raw_[i];
                    if (std::isdigit(static_cast<unsigned char>(ch))) {
                        numStr.push_back(ch);
                        ++i;
                    } else if (ch == '.' && !sawDot) {
                        sawDot = true;
                        numStr.push_back('.');
                        ++i;
                    } else if (!inFunc && ch == ',' && !sawDot && i + 1 < raw_.size() &&
                               std::isdigit(static_cast<unsigned char>(raw_[i + 1]))) {
                        sawDot = true;
                        numStr.push_back('.');
                        ++i;
                    } else {
                        break;
                    }
                }
                if (i < raw_.size() && (raw_[i] == 'e' || raw_[i] == 'E')) {
                    size_t ei = i + 1;
                    if (ei < raw_.size() && (raw_[ei] == '+' || raw_[ei] == '-')) ++ei;
                    if (ei < raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[ei]))) {
                        numStr.append(raw_, i, ei - i);
                        i = ei;
                        while (i < raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[i]))) {
                            numStr.push_back(raw_[i++]);
                        }
                    }
                }
                char* end = nullptr;
                const f64 v = std::strtod(numStr.c_str(), &end);
                if (end != numStr.c_str() + numStr.size() || !std::isfinite(v)) return false;
                tokens_.push_back({TokKind::Number, v, {}});
                continue;
            }

            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                std::string id;
                while (i < raw_.size() && (std::isalnum(static_cast<unsigned char>(raw_[i])) || raw_[i] == '_')) {
                    id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw_[i]))));
                    ++i;
                }
                size_t look = i;
                while (look < raw_.size() && std::isspace(static_cast<unsigned char>(raw_[look]))) ++look;
                const bool followedByParen = (look < raw_.size() && raw_[look] == '(');
                tokens_.push_back({TokKind::Ident, 0.0, std::move(id)});
                if (followedByParen) {
                    parenIsFunc.push_back(true);
                    tokens_.push_back({TokKind::Op, 0.0, "("});
                    i = look + 1;
                }
                continue;
            }

            if (c == '*' && i + 1 < raw_.size() && raw_[i + 1] == '*') {
                tokens_.push_back({TokKind::Op, 0.0, "**"});
                i += 2;
                continue;
            }
            if (c == '(') {
                parenIsFunc.push_back(false);
                tokens_.push_back({TokKind::Op, 0.0, "("});
                ++i;
                continue;
            }
            if (c == ')') {
                if (!parenIsFunc.empty()) parenIsFunc.pop_back();
                tokens_.push_back({TokKind::Op, 0.0, ")"});
                ++i;
                continue;
            }
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '^' || c == ',') {
                tokens_.push_back({TokKind::Op, 0.0, std::string(1, c)});
                ++i;
                continue;
            }
            return false;
        }
        tokens_.push_back({TokKind::Eof, 0.0, {}});
        return true;
    }

    bool peekOp(std::string_view op) const {
        return tokens_[pos_].kind == TokKind::Op && tokens_[pos_].text == op;
    }
    bool takeOp(std::string_view op) {
        if (!peekOp(op)) return false;
        ++pos_;
        return true;
    }

    static bool evalConstant(std::string_view name, f64& out) {
        if (name == "pi")  { out = kPiD; return true; }
        if (name == "e")   { out = 2.71828182845904523536; return true; }
        if (name == "tau") { out = 2.0 * kPiD; return true; }
        if (name == "phi") { out = 1.61803398874989484820; return true; }
        return false;
    }

    static bool evalFunction(std::string_view name, const std::vector<f64>& args, f64& out) {
        const size_t n = args.size();
        auto check1 = [&]() -> bool { return n == 1u; };
        auto check2 = [&]() -> bool { return n == 2u; };
        f64 r = 0.0;
        if (name == "abs"   && check1()) r = std::abs(args[0]);
        else if (name == "sqrt"  && check1()) { if (args[0] < 0.0) return false; r = std::sqrt(args[0]); }
        else if (name == "cbrt"  && check1()) r = std::cbrt(args[0]);
        else if (name == "sin"   && check1()) r = std::sin(args[0]);
        else if (name == "cos"   && check1()) r = std::cos(args[0]);
        else if (name == "tan"   && check1()) r = std::tan(args[0]);
        else if (name == "asin"  && check1()) r = std::asin(args[0]);
        else if (name == "acos"  && check1()) r = std::acos(args[0]);
        else if (name == "atan"  && check1()) r = std::atan(args[0]);
        else if (name == "atan2" && check2()) r = std::atan2(args[0], args[1]);
        else if (name == "sinh"  && check1()) r = std::sinh(args[0]);
        else if (name == "cosh"  && check1()) r = std::cosh(args[0]);
        else if (name == "tanh"  && check1()) r = std::tanh(args[0]);
        else if (name == "exp"   && check1()) r = std::exp(args[0]);
        else if ((name == "ln" || name == "log") && check1()) { if (args[0] <= 0.0) return false; r = std::log(args[0]); }
        else if (name == "log10" && check1()) { if (args[0] <= 0.0) return false; r = std::log10(args[0]); }
        else if (name == "log2"  && check1()) { if (args[0] <= 0.0) return false; r = std::log2(args[0]); }
        else if (name == "floor" && check1()) r = std::floor(args[0]);
        else if (name == "ceil"  && check1()) r = std::ceil(args[0]);
        else if (name == "round" && check1()) r = std::round(args[0]);
        else if (name == "trunc" && check1()) r = std::trunc(args[0]);
        else if (name == "sign"  && check1()) r = (args[0] > 0.0) ? 1.0 : (args[0] < 0.0 ? -1.0 : 0.0);
        else if (name == "pow"   && check2()) r = std::pow(args[0], args[1]);
        else if (name == "rad"   && check1()) r = args[0] * (kPiD / 180.0);
        else if (name == "deg"   && check1()) r = args[0] * (180.0 / kPiD);
        else if (name == "clamp" && n == 3u)  r = std::max(args[1], std::min(args[2], args[0]));
        else if (name == "min"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::min(r, args[k]); }
        else if (name == "max"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::max(r, args[k]); }
        else if (name == "hypot" && n >= 1u) { f64 s = 0.0; for (f64 v : args) s += v * v; r = std::sqrt(s); }
        else return false;
        if (!std::isfinite(r)) return false;
        out = r;
        return true;
    }

    bool parseAddSub(f64& out) {
        if (!parseMulDiv(out)) return false;
        while (true) {
            if (takeOp("+")) {
                f64 rhs = 0.0;
                if (!parseMulDiv(rhs)) return false;
                out += rhs;
            } else if (takeOp("-")) {
                f64 rhs = 0.0;
                if (!parseMulDiv(rhs)) return false;
                out -= rhs;
            } else break;
            if (!std::isfinite(out)) return false;
        }
        return true;
    }

    bool parseMulDiv(f64& out) {
        if (!parseUnary(out)) return false;
        while (true) {
            if (takeOp("*")) {
                f64 rhs = 0.0;
                if (!parseUnary(rhs)) return false;
                out *= rhs;
            } else if (takeOp("/")) {
                f64 rhs = 0.0;
                if (!parseUnary(rhs) || rhs == 0.0) return false;
                out /= rhs;
            } else if (takeOp("%")) {
                f64 rhs = 0.0;
                if (!parseUnary(rhs) || rhs == 0.0) return false;
                out = std::fmod(out, rhs);
            } else break;
            if (!std::isfinite(out)) return false;
        }
        return true;
    }

    bool parseUnary(f64& out) {
        if (++depth_ > 128) return false;
        bool ok = false;
        if (takeOp("+")) {
            ok = parseUnary(out);
        } else if (takeOp("-")) {
            ok = parseUnary(out);
            if (ok) out = -out;
        } else {
            ok = parsePower(out);
        }
        --depth_;
        return ok;
    }

    bool parsePower(f64& out) {
        if (!parsePrimary(out)) return false;
        if (takeOp("^") || takeOp("**")) {
            f64 expVal = 0.0;
            if (!parseUnary(expVal)) return false;
            out = std::pow(out, expVal);
            if (!std::isfinite(out)) return false;
        }
        return true;
    }

    bool parsePrimary(f64& out) {
        if (++depth_ > 128) return false;
        bool ok = false;
        const Tok& t = tokens_[pos_];
        if (t.kind == TokKind::Number) {
            out = t.num;
            ++pos_;
            ok = true;
        } else if (t.kind == TokKind::Ident) {
            const std::string name = t.text;
            ++pos_;
            if (takeOp("(")) {
                std::vector<f64> args;
                if (!takeOp(")")) {
                    while (true) {
                        f64 arg = 0.0;
                        if (!parseAddSub(arg)) { --depth_; return false; }
                        args.push_back(arg);
                        if (!takeOp(",")) break;
                    }
                    if (!takeOp(")")) { --depth_; return false; }
                }
                ok = evalFunction(name, args, out);
            } else {
                ok = evalConstant(name, out);
            }
        } else if (takeOp("(")) {
            ok = parseAddSub(out) && takeOp(")");
        }
        --depth_;
        return ok && std::isfinite(out);
    }

    std::string      raw_;
    std::vector<Tok> tokens_;
    size_t           pos_   = 0;
    int              depth_ = 0;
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
        EntityId                 id;
        u32                      occKey;
        u32                      meshIndex;
        Mat4d                    world;
        f64                      sphereT;
        bool                     transparent;
        ActiveSymmetryOccurrence symOcc{};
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

    if (scene.hasActiveGenerators()) {
        std::vector<EvaluatedOccurrence> localOccs;
        const auto& occs = !scene.lastEvaluatedOccurrences().empty()
            ? scene.lastEvaluatedOccurrences()
            : (scene.collectEvaluatedOccurrences(localOccs, true), localOccs);
        for (u32 oi = 0; oi < static_cast<u32>(occs.size()); ++oi) {
            const auto& occ = occs[oi];
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex == kInvalidU32) continue;
            const BoundingSphere4f& ls = occ.localSphere;
            const Vec3d wc = occ.world.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * occ.world.maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                ActiveSymmetryOccurrence symOcc{};
                EntityId pickId = occ.ownerId;
                if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid()) {
                    pickId             = occ.symmetrySourceId;
                    symOcc.sourceId    = occ.symmetrySourceId;
                    symOcc.ownerId     = occ.ownerId;
                    symOcc.sourceToOcc = occ.sourceToOccurrence;
                    symOcc.active      = true;
                }
                const bool transp = isMatTransparent(occ.materialId, occ.matType, occ.colorRgba8);
                cands.push_back({pickId, oi + 1u, occ.meshIndex, occ.world, t, transp, symOcc});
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
                cands.push_back({ids[i], i + 1u, mIdxs[i], worlds[i], t, transp, {}});
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return a.sphereT < b.sphereT;
    });

    struct LayerHit {
        EntityId                 id;
        u32                      occKey;
        f64                      distance;
        bool                     transparent;
        ActiveSymmetryOccurrence symOcc{};
    };
    std::vector<LayerHit> hits;
    hits.reserve(std::min<size_t>(cands.size(), maxResults));

    // Exact narrow-phase ray-triangle test across all nearby candidates (AABB broad-phase, zero 300k tri cap!)
    const size_t limit = std::min<size_t>(cands.size(), 512);
    for (size_t k = 0; k < limit; ++k) {
        const u32 mIdx = cands[k].meshIndex;
        if (mIdx >= meshes.size()) {
            hits.push_back({cands[k].id, cands[k].occKey, cands[k].sphereT, cands[k].transparent, cands[k].symOcc});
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
            if (worldT > 0.0) hits.push_back({cands[k].id, cands[k].occKey, worldT, cands[k].transparent, cands[k].symOcc});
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
            return u.id == h.id &&
                   u.symOcc.active == h.symOcc.active &&
                   std::abs(u.distance - h.distance) <= 1e-4;
        }) != uniqueHits.end();
        if (!dupSameDepth) {
            uniqueHits.push_back({h.id, h.distance, h.symOcc});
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
                                        EntityId gpuFrontHit,
                                        ActiveSymmetryOccurrence gpuFrontSymOcc,
                                        ActiveSymmetryOccurrence* outSymOcc,
                                        bool allowCycle) {
    if (outSymOcc) *outSymOcc = {};
    auto vecEq = [](const Vec3d& a, const Vec3d& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    auto symOccEq = [](const ActiveSymmetryOccurrence& a, const ActiveSymmetryOccurrence& b) {
        if (a.active != b.active) return false;
        if (!a.active) return true;
        if (a.sourceId != b.sourceId || a.ownerId != b.ownerId) return false;
        for (int k = 0; k < 16; ++k) {
            if (std::abs(a.sourceToOcc.m[k] - b.sourceToOcc.m[k]) > 1e-5) return false;
        }
        return true;
    };
    auto entryEq = [&](const StackEntry& a, const StackEntry& b) {
        return a.id == b.id && symOccEq(a.symOcc, b.symOcc);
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
         (lastReturned_.id.isValid() && curSelection.size() == 1 && curSelection[0] == lastReturned_.id));

    const f32 dx = mouseX - lastX_;
    const f32 dy = mouseY - lastY_;
    const bool sameSpot =
        allowCycle &&
        hasLastClick_ &&
        cameraSame &&
        sceneSame &&
        selectionSame &&
        (dx * dx + dy * dy <= 64.0f);

    if (sameSpot && stack_.size() > 1) {
        stackIndex_ = (stackIndex_ + 1) % stack_.size();
        const StackEntry& next = stack_[stackIndex_];
        if (scene.isAlive(next.id)) {
            lastSelection_ = curSelection;
            lastReturned_  = next;
            if (outSymOcc) *outSymOcc = next.symOcc;
            return next.id;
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

    const StackEntry frontEntry{gpuFrontHit, gpuFrontSymOcc};

    if (sameSpot) {
        // Keep initial click anchor (lastX_, lastY_) intact while building stacked hits!
        saveContext();
        stack_.clear();
        stackIndex_ = 0;

        Vec3d ro{}, rd{};
        cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, ro, rd);
        const auto all = rayPickAllEntities(scene, meshes, ro, rd, 32);
        for (const auto& h : all) stack_.push_back({h.id, h.symOcc});
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            const bool exists = std::find_if(stack_.begin(), stack_.end(), [&](const StackEntry& e) {
                return entryEq(e, frontEntry);
            }) != stack_.end();
            if (!exists) {
                stack_.insert(stack_.begin(), frontEntry);
            }
        }
        if (stack_.size() > 1) {
            // Advance past front hit onto the next occluded/transparent layer or reflection!
            if (entryEq(stack_[0], frontEntry)) stackIndex_ = 1;
            lastReturned_ = stack_[stackIndex_];
            if (outSymOcc) *outSymOcc = lastReturned_.symOcc;
            return lastReturned_.id;
        }
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            if (stack_.empty()) stack_.push_back(frontEntry);
            lastReturned_ = frontEntry;
            if (outSymOcc) *outSymOcc = frontEntry.symOcc;
            return gpuFrontHit;
        }
        hasLastClick_ = false;
        lastReturned_ = {};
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
        stack_.push_back(frontEntry);
        lastReturned_ = frontEntry;
        if (outSymOcc) *outSymOcc = frontEntry.symOcc;
        return gpuFrontHit;
    }
    hasLastClick_ = false;
    lastSelection_.clear();
    lastReturned_ = {};
    return EntityId::invalid();
}

bool parseFiniteExpression(std::string_view input, f64& outValue) {
    if (input.empty() || input.size() > 4096) return false;

    // Normalize UTF-8 Unicode digits (Fullwidth 0-9, Arabic-Indic, Eastern Arabic/Persian),
    // Unicode minus/en-dash/multiply/divide/pi, fullwidth operators -> ASCII (comma preserved for functions vs scalar decimals).
    std::string norm;
    norm.reserve(input.size() + 8);
    for (size_t i = 0; i < input.size(); ++i) {
        const u8 b0 = static_cast<u8>(input[i]);
        if (b0 < 128) {
            norm.push_back(static_cast<char>(b0));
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
            if (b0 == 0xCF && b1 == 0x80) { norm.append("pi"); i += 1; continue; } // π U+03C0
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
                if (b2 == 0x8C) { norm.push_back(','); i += 2; continue; } // ，
                if (b2 == 0x8E) { norm.push_back('.'); i += 2; continue; } // ．
                if (b2 == 0x8B) { norm.push_back('+'); i += 2; continue; } // ＋
                if (b2 == 0x8D) { norm.push_back('-'); i += 2; continue; } // －
                if (b2 == 0x8A) { norm.push_back('*'); i += 2; continue; } // ＊
                if (b2 == 0x8F) { norm.push_back('/'); i += 2; continue; } // ／
                if (b2 == 0x88) { norm.push_back('('); i += 2; continue; } // （
                if (b2 == 0x89) { norm.push_back(')'); i += 2; continue; } // ）
                if (b2 == 0x9D) { norm.push_back('='); i += 2; continue; } // ＝
                if (b2 == 0x85) { norm.push_back('%'); i += 2; continue; } // ％
                if (b2 == 0xBE) { norm.push_back('^'); i += 2; continue; } // ＾
            }
            return false;
        }
        return false;
    }

    ExprParser parser(std::move(norm));
    return parser.parse(outValue);
}

} // namespace frame::editor
