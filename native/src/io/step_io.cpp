#include "io/step_io.hpp"
#include "io/web_io.hpp"

#include "core/math.hpp"
#include "core/utf8_path.hpp"
#include "geometry/spline_patch.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <new>
#include <stdexcept>
#include <cctype>
#include <cmath>
#include <cstdlib>
#ifndef __EMSCRIPTEN__
#include <fstream>
#endif
#include <iomanip>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::io {

namespace {

// =============================================================================
// ISO 10303-21 Part-21 Recursive Value AST & Parser
// =============================================================================

struct StepVal {
    enum class Kind : u8 { Null, Unset, Ref, Number, String, Enum, List, Typed };
    Kind                 kind = Kind::Null;
    u32                  refId = 0;
    f64                  num   = 0.0;
    std::string          str;
    std::vector<StepVal> list;
};

struct StepEntity {
    u32                  id = 0;
    std::string          type; // Uppercase primary entity type (or "COMPOUND")
    std::vector<StepVal> args;
    // For complex/compound entities like (BOUNDED_SURFACE() B_SPLINE_SURFACE(...) RATIONAL_B_SPLINE_SURFACE(...))
    std::vector<std::pair<std::string, std::vector<StepVal>>> parts;

    const std::vector<StepVal>* findPart(std::string_view partName) const {
        if (type == partName) return &args;
        for (const auto& [k, v] : parts) {
            if (k == partName) return &v;
        }
        return nullptr;
    }

    bool hasPart(std::string_view partName) const {
        return findPart(partName) != nullptr;
    }
};

std::string toUpperAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

class StepParser {
public:
    explicit StepParser(std::string_view src) : src_(src) {}

    bool parseDataSection(std::unordered_map<u32, StepEntity>& outEntities) {
        skipWsAndComments();
        if (!matchWord("ISO-10303-21") || !take(';')) return false;
        // Scan the header lexically so quoted descriptions/comments cannot
        // manufacture a DATA delimiter or an end marker.
        bool haveData = false;
        while (!failed_ && pos_ < src_.size()) {
            skipWsAndComments();
            if (matchWord("DATA")) { haveData = take(';'); break; }
            if (!skipStatement()) return false;
        }
        if (!haveData) return false;
        while (!failed_ && pos_ < src_.size()) {
            skipWsAndComments();
            if (matchWord("ENDSEC")) {
                if (!take(';')) return false;
                skipWsAndComments();
                if (!matchWord("END-ISO-10303-21") || !take(';')) return false;
                skipWsAndComments();
                return !failed_ && pos_ == src_.size();
            }
            if (!take('#')) return false;
            const u32 id = parseUint();
            if (!id || !take('=')) return false;
            skipWsAndComments();
            StepEntity ent{};
            ent.id = id;
            if (pos_ < src_.size() && src_[pos_] == '(') {
                ++pos_;
                ent.type = "COMPOUND";
                while (!failed_) {
                    skipWsAndComments();
                    if (pos_ >= src_.size()) return false;
                    if (src_[pos_] == ')') { ++pos_; break; }
                    std::string type = toUpperAscii(parseIdent());
                    if (type.empty()) return false;
                    auto args = parseArgList(0);
                    ent.parts.emplace_back(std::move(type), std::move(args));
                }
                if (ent.parts.empty()) return false;
            } else {
                ent.type = toUpperAscii(parseIdent());
                if (ent.type.empty()) return false;
                ent.args = parseArgList(0);
            }
            if (failed_ || !take(';') || !outEntities.emplace(id, std::move(ent)).second) return false;
        }
        return false;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;
    bool failed_ = false;

    void skipWsAndComments() {
        while (pos_ < src_.size()) {
            if (std::isspace(static_cast<unsigned char>(src_[pos_]))) { ++pos_; continue; }
            if (pos_ + 1 < src_.size() && src_[pos_] == '/' && src_[pos_ + 1] == '*') {
                const size_t end = src_.find("*/", pos_ + 2);
                if (end == std::string_view::npos) { failed_ = true; pos_ = src_.size(); return; }
                pos_ = end + 2;
                continue;
            }
            break;
        }
    }
    bool take(char c) {
        skipWsAndComments();
        if (failed_ || pos_ >= src_.size() || src_[pos_] != c) { failed_ = true; return false; }
        ++pos_; return true;
    }
    bool matchWord(std::string_view word) {
        if (word.size() > src_.size() - pos_) return false;
        for (size_t i = 0; i < word.size(); ++i)
            if (std::toupper(static_cast<unsigned char>(src_[pos_ + i])) != word[i]) return false;
        const size_t end = pos_ + word.size();
        if (end < src_.size() && (std::isalnum(static_cast<unsigned char>(src_[end])) || src_[end] == '_')) return false;
        pos_ = end; return true;
    }
    bool skipStatement() {
        while (pos_ < src_.size() && !failed_) {
            skipWsAndComments();
            if (pos_ >= src_.size()) break;
            if (src_[pos_] == '\'') { parseString(); continue; }
            if (src_[pos_++] == ';') return true;
        }
        return false;
    }
    u32 parseUint() {
        const size_t start = pos_;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        u32 value = 0;
        const auto result = std::from_chars(src_.data()+start, src_.data()+pos_, value);
        if (result.ec != std::errc{} || result.ptr != src_.data()+pos_ || !value) failed_ = true;
        return value;
    }
    std::string parseIdent() {
        skipWsAndComments();
        const size_t start = pos_;
        if (pos_ >= src_.size() || !(std::isalpha(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_')) return {};
        while (pos_ < src_.size() && (std::isalnum(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_')) ++pos_;
        return std::string(src_.substr(start, pos_-start));
    }
    std::string parseString() {
        std::string out;
        if (!take('\'')) return out;
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '\'') {
                if (pos_ < src_.size() && src_[pos_] == '\'') ++pos_;
                else return out;
            }
            out.push_back(c);
        }
        failed_ = true;
        return out;
    }
    std::vector<StepVal> parseArgList(unsigned depth) {
        std::vector<StepVal> result;
        if (depth > 64 || !take('(')) { failed_ = true; return result; }
        skipWsAndComments();
        if (pos_ < src_.size() && src_[pos_] == ')') { ++pos_; return result; }
        while (!failed_) {
            result.push_back(parseValue(depth + 1));
            skipWsAndComments();
            if (failed_ || pos_ >= src_.size()) { failed_ = true; break; }
            if (src_[pos_] == ')') { ++pos_; return result; }
            if (!take(',')) break;
        }
        return result;
    }
    StepVal parseValue(unsigned depth) {
        StepVal value{};
        skipWsAndComments();
        if (failed_ || depth > 64 || pos_ >= src_.size()) { failed_ = true; return value; }
        const char c = src_[pos_];
        if (c == '$' || c == '*') { ++pos_; value.kind = c == '$' ? StepVal::Kind::Null : StepVal::Kind::Unset; return value; }
        if (c == '#') { ++pos_; value.kind = StepVal::Kind::Ref; value.refId = parseUint(); return value; }
        if (c == '\'') { value.kind = StepVal::Kind::String; value.str = parseString(); return value; }
        if (c == '(') { value.kind = StepVal::Kind::List; value.list = parseArgList(depth + 1); return value; }
        if (c == '.' && (pos_+1 >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_+1])))) {
            ++pos_; const size_t start = pos_;
            while (pos_ < src_.size() && (std::isalnum(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_')) ++pos_;
            value.kind = StepVal::Kind::Enum; value.str = toUpperAscii(src_.substr(start,pos_-start));
            if (value.str.empty() || !take('.')) failed_ = true;
            return value;
        }
        if (c == '-' || c == '+' || c == '.' || std::isdigit(static_cast<unsigned char>(c))) {
            const size_t start = pos_;
            while (pos_ < src_.size()) {
                const char n = src_[pos_];
                if (!(std::isdigit(static_cast<unsigned char>(n)) || n == '+' || n == '-' || n == '.' || n == 'e' || n == 'E')) break;
                ++pos_;
            }
            const std::string number(src_.substr(start,pos_-start));
            char* end = nullptr;
            value.kind = StepVal::Kind::Number;
            value.num = std::strtod(number.c_str(), &end);
            if (end != number.c_str()+number.size() || end == number.c_str() || !std::isfinite(value.num)) failed_ = true;
            return value;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            value.kind = StepVal::Kind::Typed;
            value.str = toUpperAscii(parseIdent());
            value.list = parseArgList(depth + 1);
            return value;
        }
        failed_ = true;
        return value;
    }
};

// =============================================================================
// STEP Geometry & B-Rep Evaluator
// =============================================================================

struct Placement3D {
    Vec3d origin{0.0, 0.0, 0.0};
    Vec3d xAxis{1.0, 0.0, 0.0};
    Vec3d yAxis{0.0, 1.0, 0.0};
    Vec3d zAxis{0.0, 0.0, 1.0};

    Vec3d toWorld(Vec3d local) const {
        return origin + xAxis * local.x + yAxis * local.y + zAxis * local.z;
    }
    Vec3d toLocal(Vec3d world) const {
        const Vec3d d = world - origin;
        return {dot(d, xAxis), dot(d, yAxis), dot(d, zAxis)};
    }
};

// Cox-de Boor B-spline basis evaluation (non-uniform knots)
void evalBSplineBasis(int degree, f64 u, std::span<const f64> knots, int numCtrl, std::vector<f64>& outN) {
    outN.assign(static_cast<size_t>(numCtrl), 0.0);
    if (numCtrl <= 0 || degree < 0 || static_cast<int>(knots.size()) < numCtrl + degree + 1) return;

    const f64 uMin = knots[static_cast<size_t>(degree)];
    const f64 uMax = knots[static_cast<size_t>(numCtrl)];
    u = std::clamp(u, uMin, uMax);

    for (int i = 0; i < numCtrl; ++i) {
        const f64 k0 = knots[static_cast<size_t>(i)];
        const f64 k1 = knots[static_cast<size_t>(i + 1)];
        outN[static_cast<size_t>(i)] = ((u >= k0 && u < k1) || (u == uMax && u >= k0 && u <= k1 && i == numCtrl - 1)) ? 1.0 : 0.0;
    }
    // Ensure boundary endpoint hits last non-degenerate knot span cleanly
    f64 sum0 = 0.0;
    for (f64 v : outN) sum0 += v;
    if (sum0 < 0.5) outN[static_cast<size_t>(numCtrl - 1)] = 1.0;

    std::vector<f64> nextN(static_cast<size_t>(numCtrl), 0.0);
    for (int p = 1; p <= degree; ++p) {
        std::fill(nextN.begin(), nextN.end(), 0.0);
        for (int i = 0; i < numCtrl; ++i) {
            const f64 d1 = knots[static_cast<size_t>(i + p)] - knots[static_cast<size_t>(i)];
            const f64 d2 = knots[static_cast<size_t>(i + p + 1)] - knots[static_cast<size_t>(i + 1)];
            f64 val = 0.0;
            if (std::abs(d1) > 1e-12) val += ((u - knots[static_cast<size_t>(i)]) / d1) * outN[static_cast<size_t>(i)];
            if (i + 1 < numCtrl && std::abs(d2) > 1e-12) {
                val += ((knots[static_cast<size_t>(i + p + 1)] - u) / d2) * outN[static_cast<size_t>(i + 1)];
            }
            nextN[static_cast<size_t>(i)] = val;
        }
        outN.swap(nextN);
    }
}

struct StepSceneEval {
    const std::unordered_map<u32, StepEntity>& ents;
    f64 unitScale = 0.001; // Default STEP mm -> meters

    const StepEntity* get(u32 id) const {
        auto it = ents.find(id);
        return it != ents.end() ? &it->second : nullptr;
    }

    const StepEntity* getRef(const StepVal& v) const {
        return (v.kind == StepVal::Kind::Ref) ? get(v.refId) : nullptr;
    }

    bool readVec3(const StepVal& listVal, Vec3d& out, bool applyUnit) const {
        if (listVal.kind != StepVal::Kind::List || listVal.list.size() < 2 || listVal.list.size() > 3) return false;
        const f64 s = applyUnit ? unitScale : 1.0;
        for (const auto& v : listVal.list) if (v.kind != StepVal::Kind::Number) return false;
        out = {listVal.list[0].num * s, listVal.list[1].num * s, listVal.list.size() == 3 ? listVal.list[2].num * s : 0.0};
        return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) &&
               std::abs(out.x) <= std::numeric_limits<f32>::max() && std::abs(out.y) <= std::numeric_limits<f32>::max() && std::abs(out.z) <= std::numeric_limits<f32>::max();
    }

    bool evalPoint(u32 id, Vec3d& out, unsigned depth = 0) const {
        if (depth > 16) return false;
        const auto* e = get(id);
        if (!e) return false;
        if (e->type == "CARTESIAN_POINT" && e->args.size() >= 2) {
            return readVec3(e->args[1], out, true);
        }
        if (e->type == "VERTEX_POINT" && e->args.size() >= 2 && e->args[1].kind == StepVal::Kind::Ref) {
            return evalPoint(e->args[1].refId, out, depth + 1);
        }
        return false;
    }

    bool evalDirection(u32 id, Vec3d& out) const {
        const auto* e = get(id);
        if (!e || e->type != "DIRECTION" || e->args.size() < 2) return false;
        if (!readVec3(e->args[1], out, false)) return false;
        const f64 l = length(out);
        if (l < 1e-12) return false;
        out = out * (1.0 / l);
        return true;
    }

    Placement3D evalPlacement(u32 id) const {
        Placement3D pl{};
        const auto* e = get(id);
        if (!e || e->type != "AXIS2_PLACEMENT_3D") return pl;
        if (e->args.size() >= 2 && e->args[1].kind == StepVal::Kind::Ref) evalPoint(e->args[1].refId, pl.origin);
        bool hasZ = (e->args.size() >= 3 && e->args[2].kind == StepVal::Kind::Ref && evalDirection(e->args[2].refId, pl.zAxis));
        bool hasX = (e->args.size() >= 4 && e->args[3].kind == StepVal::Kind::Ref && evalDirection(e->args[3].refId, pl.xAxis));
        if (!hasZ) pl.zAxis = {0.0, 0.0, 1.0};
        if (hasX) {
            pl.xAxis = pl.xAxis - pl.zAxis * dot(pl.xAxis, pl.zAxis);
            if (length(pl.xAxis) < 1e-9) hasX = false;
            else pl.xAxis = normalize(pl.xAxis);
        }
        if (!hasX) {
            const Vec3d ref = (std::abs(pl.zAxis.x) < 0.8) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
            pl.xAxis = normalize(cross(ref, pl.zAxis));
        }
        pl.yAxis = normalize(cross(pl.zAxis, pl.xAxis));
        return pl;
    }

    f64 detectUnitScale() const {
        for (const auto& [id, e] : ents) {
            if (e.hasPart("CONVERSION_BASED_UNIT")) {
                if (const auto* cbu = e.findPart("CONVERSION_BASED_UNIT"); cbu && !cbu->empty()) {
                    const std::string un = toUpperAscii((*cbu)[0].str);
                    if (un.find("INCH") != std::string::npos) return 0.0254;
                    if (un.find("FOOT") != std::string::npos || un.find("FEET") != std::string::npos) return 0.3048;
                }
            }
            if (e.hasPart("LENGTH_UNIT") && e.hasPart("SI_UNIT")) {
                if (const auto* si = e.findPart("SI_UNIT"); si && si->size() >= 2) {
                    const std::string pfx = (*si)[0].str;
                    if (pfx == "MILLI") return 0.001;
                    if (pfx == "CENTI") return 0.01;
                    if (pfx == "MICRO") return 1e-6;
                    if (pfx.empty() || (*si)[0].kind == StepVal::Kind::Null) return 1.0;
                }
            }
            if (e.type == "SI_UNIT" && e.args.size() >= 2 && e.args[1].str == "METRE") {
                const std::string pfx = e.args[0].str;
                if (pfx == "MILLI") return 0.001;
                if (pfx == "CENTI") return 0.01;
                if (pfx.empty() || e.args[0].kind == StepVal::Kind::Null) return 1.0;
            }
        }
        return 0.001; // Standard CAD mm -> meters
    }

    // Samples an oriented edge curve from start -> end (excluding duplicate final vertex)
    void sampleEdgeCurve(const StepEntity& ec, Vec3d pStart, Vec3d pEnd, bool sense, std::vector<Vec3d>& outPts) const {
        const auto* geom = (ec.args.size() >= 4) ? getRef(ec.args[3]) : nullptr;
        // Unwrap ISO 10303-42 SURFACE_CURVE / SEAM_CURVE / INTERSECTION_CURVE to underlying 3D curve_3d (arg[1])
        for (int depth = 0; depth < 4 && geom; ++depth) {
            if ((geom->type == "SURFACE_CURVE" || geom->type == "SEAM_CURVE" || geom->type == "INTERSECTION_CURVE") &&
                geom->args.size() >= 2 && geom->args[1].kind == StepVal::Kind::Ref) {
                geom = getRef(geom->args[1]);
            } else {
                break;
            }
        }
        if (!geom || geom->type == "LINE") {
            outPts.push_back(sense ? pStart : pEnd);
            return;
        }

        const Vec3d a = sense ? pStart : pEnd;
        const Vec3d b = sense ? pEnd : pStart;

        if (geom->type == "CIRCLE" || geom->type == "ELLIPSE") {
            if (geom->args.size() < 3 || geom->args[1].kind != StepVal::Kind::Ref) {
                outPts.push_back(a);
                return;
            }
            const Placement3D pl = evalPlacement(geom->args[1].refId);
            const f64 rx = geom->args[2].num * unitScale;
            const f64 ry = (geom->type == "ELLIPSE" && geom->args.size() >= 4) ? (geom->args[3].num * unitScale) : rx;
            if (rx < 1e-9 || ry < 1e-9) { outPts.push_back(a); return; }

            const Vec3d la = pl.toLocal(a);
            const Vec3d lb = pl.toLocal(b);
            const f64 t0 = std::atan2(la.y / ry, la.x / rx);
            const f64 t1 = std::atan2(lb.y / ry, lb.x / rx);
            const bool isFull = (length(b - a) < std::max(rx, ry) * 1e-4);

            f64 dTheta = t1 - t0;
            if (isFull) {
                dTheta = sense ? (2.0 * kPiD) : (-2.0 * kPiD);
            } else if (sense) {
                while (dTheta <= 1e-6) dTheta += 2.0 * kPiD;
            } else {
                while (dTheta >= -1e-6) dTheta -= 2.0 * kPiD;
            }

            const u32 segs = std::clamp<u32>(static_cast<u32>(std::ceil(std::abs(dTheta) / (kPiD / 12.0))), 3u, 48u);
            for (u32 k = 0; k < segs; ++k) {
                const f64 th = t0 + dTheta * (static_cast<f64>(k) / static_cast<f64>(segs));
                outPts.push_back(pl.toWorld({rx * std::cos(th), ry * std::sin(th), 0.0}));
            }
            return;
        }

        // B_SPLINE_CURVE_WITH_KNOTS / RATIONAL_B_SPLINE_CURVE (Cox-de Boor)
        if (geom->hasPart("B_SPLINE_CURVE_WITH_KNOTS") || geom->hasPart("B_SPLINE_CURVE")) {
            const auto* bsc = geom->findPart("B_SPLINE_CURVE_WITH_KNOTS");
            const auto* base = geom->findPart("B_SPLINE_CURVE");
            const auto* srcArgs = bsc ? bsc : base;
            if (srcArgs && srcArgs->size() >= 3) {
                const size_t offset = (geom->type == "COMPOUND") ? 0u : 1u; // Standalone has name at [0]
                if (srcArgs->size() >= offset + 2) {
                    const f64 degree = (*srcArgs)[offset].num;
                    if (degree < 0 || degree > std::numeric_limits<int>::max()-1.0 || degree != std::floor(degree) || degree >= (*srcArgs)[offset+1].list.size()) return;
                    const int deg = static_cast<int>(degree);
                    const auto& cpList = (*srcArgs)[offset + 1].list;
                    std::vector<Vec3d> cps;
                    cps.reserve(cpList.size());
                    for (const auto& cpv : cpList) {
                        Vec3d pt{};
                        if (cpv.kind == StepVal::Kind::Ref && evalPoint(cpv.refId, pt)) cps.push_back(pt);
                    }
                    std::vector<f64> weights(cps.size(), 1.0);
                    if (const auto* rbs = geom->findPart("RATIONAL_B_SPLINE_CURVE"); rbs && !rbs->empty() && (*rbs)[0].kind == StepVal::Kind::List) {
                        for (size_t i = 0; i < std::min(weights.size(), (*rbs)[0].list.size()); ++i) {
                            weights[i] = std::max((*rbs)[0].list[i].num, 1e-6);
                        }
                    }
                    // Build expanded knot vector
                    std::vector<f64> knots;
                    const auto* kwk = geom->findPart("B_SPLINE_CURVE_WITH_KNOTS");
                    if (kwk) {
                        // Mults & knots are the first 2 lists after degree/ctrlPts (or at [0],[1] in compound part)
                        size_t mIdx = (geom->type == "COMPOUND") ? 0u : (offset + 5u);
                        if (mIdx + 1 < kwk->size() && (*kwk)[mIdx].kind == StepVal::Kind::List && (*kwk)[mIdx + 1].kind == StepVal::Kind::List) {
                            const auto& mults = (*kwk)[mIdx].list;
                            const auto& kvals = (*kwk)[mIdx + 1].list;
                            for (size_t i = 0; i < std::min(mults.size(), kvals.size()); ++i) {
                                const int m = static_cast<int>(std::clamp(mults[i].num, 1.0, 16.0));
                                for (int r = 0; r < m; ++r) knots.push_back(kvals[i].num);
                            }
                        }
                    }
                    const int nc = static_cast<int>(cps.size());
                    if (nc >= deg + 1) {
                        if (static_cast<int>(knots.size()) < nc + deg + 1) {
                            knots.clear();
                            for (int i = 0; i <= deg; ++i) knots.push_back(0.0);
                            const int interior = nc - deg - 1;
                            for (int i = 1; i <= interior; ++i) knots.push_back(static_cast<f64>(i) / static_cast<f64>(interior + 1));
                            for (int i = 0; i <= deg; ++i) knots.push_back(1.0);
                        }
                        const f64 u0 = knots[static_cast<size_t>(deg)];
                        const f64 u1 = knots[static_cast<size_t>(nc)];
                        const u32 segs = std::clamp<u32>(static_cast<u32>(nc * 4), 8u, 48u);
                        std::vector<f64> basis;
                        for (u32 k = 0; k < segs; ++k) {
                            const f64 t = static_cast<f64>(k) / static_cast<f64>(segs);
                            const f64 u = sense ? (u0 + (u1 - u0) * t) : (u1 - (u1 - u0) * t);
                            evalBSplineBasis(deg, u, knots, nc, basis);
                            Vec3d numPt{0, 0, 0};
                            f64 den = 0.0;
                            for (int i = 0; i < nc; ++i) {
                                const f64 w = basis[static_cast<size_t>(i)] * weights[static_cast<size_t>(i)];
                                numPt = numPt + cps[static_cast<size_t>(i)] * w;
                                den += w;
                            }
                            outPts.push_back(den > 1e-12 ? (numPt * (1.0 / den)) : a);
                        }
                        return;
                    }
                }
            }
        }

        outPts.push_back(a);
    }

    // Extracts sampled 3D loop points from FACE_OUTER_BOUND / FACE_BOUND
    std::vector<Vec3d> sampleFaceBound(const StepEntity& fb) const {
        std::vector<Vec3d> pts;
        if (fb.args.size() < 2) return pts;
        const auto* loopEnt = getRef(fb.args[1]);
        if (!loopEnt || loopEnt->args.size() < 2) return pts;
        const bool boundOrient = (fb.args.size() < 3 || fb.args[2].str != "F");

        if (loopEnt->type == "POLY_LOOP") {
            for (const auto& ptVal : loopEnt->args[1].list) {
                Vec3d pt{};
                if (ptVal.kind == StepVal::Kind::Ref && evalPoint(ptVal.refId, pt)) pts.push_back(pt);
            }
            if (!boundOrient) std::reverse(pts.begin(), pts.end());
            return pts;
        }
        if (loopEnt->type != "EDGE_LOOP") return pts;

        for (const auto& oeVal : loopEnt->args[1].list) {
            const auto* oe = getRef(oeVal);
            if (!oe || oe->type != "ORIENTED_EDGE" || oe->args.size() < 5) continue;
            const auto* ec = getRef(oe->args[3]);
            if (!ec || ec->type != "EDGE_CURVE" || ec->args.size() < 5) continue;

            Vec3d v0{}, v1{};
            if (ec->args[1].kind != StepVal::Kind::Ref || !evalPoint(ec->args[1].refId, v0)) continue;
            if (ec->args[2].kind != StepVal::Kind::Ref || !evalPoint(ec->args[2].refId, v1)) continue;

            const bool ecSense = (ec->args[4].str != "F");
            const bool oeSense = (oe->args[4].str != "F");
            sampleEdgeCurve(*ec, v0, v1, ecSense == oeSense, pts);
        }

        if (!boundOrient && pts.size() > 2) {
            std::reverse(pts.begin(), pts.end());
        }
        // Remove consecutive near-duplicates
        std::vector<Vec3d> clean;
        clean.reserve(pts.size());
        for (const Vec3d& p : pts) {
            if (clean.empty() || length(p - clean.back()) > 1e-7) clean.push_back(p);
        }
        if (clean.size() >= 2 && length(clean.front() - clean.back()) < 1e-7) clean.pop_back();
        return clean;
    }
};

// 2D ear-clipping triangulation with inner hole bridging (for STEP PLANEs with holes!)
f64 signedArea2D(const std::vector<Vec2d>& poly) {
    f64 a = 0.0;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2d& p = poly[i];
        const Vec2d& q = poly[(i + 1) % n];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

bool pointInTri2D(Vec2d p, Vec2d a, Vec2d b, Vec2d c, f64 eps = 1e-10) {
    auto cr = [](Vec2d u, Vec2d v) { return u.x * v.y - u.y * v.x; };
    const f64 c0 = cr(b - a, p - a);
    const f64 c1 = cr(c - b, p - b);
    const f64 c2 = cr(a - c, p - c);
    return (c0 >= -eps && c1 >= -eps && c2 >= -eps);
}

f64 cross2D(Vec2d u, Vec2d v) {
    return u.x * v.y - u.y * v.x;
}

f64 lengthSq2D(Vec2d v) {
    return v.x * v.x + v.y * v.y;
}

f64 length2D(Vec2d v) {
    return std::hypot(v.x, v.y);
}

bool pointInCone2D(Vec2d prev, Vec2d curr, Vec2d next, Vec2d target, f64 coneEps) {
    const Vec2d eIn  = curr - prev;
    const Vec2d eOut = next - curr;
    const Vec2d d    = target - curr;
    const f64 turn   = cross2D(eIn, eOut);
    const f64 cIn    = cross2D(eIn, d);
    const f64 cOut   = cross2D(eOut, d);
    if (turn >= 0.0) {
        return cIn >= -coneEps && cOut >= -coneEps;
    }
    return cIn >= -coneEps || cOut >= -coneEps;
}

bool segmentsIntersect2D(Vec2d p0, Vec2d p1, Vec2d q0, Vec2d q1, f64 posEps, f64 areaEps) {
    if (length2D(p0 - q0) <= posEps || length2D(p0 - q1) <= posEps ||
        length2D(p1 - q0) <= posEps || length2D(p1 - q1) <= posEps) {
        return false;
    }
    const f64 minPx = std::min(p0.x, p1.x) - posEps, maxPx = std::max(p0.x, p1.x) + posEps;
    const f64 minPy = std::min(p0.y, p1.y) - posEps, maxPy = std::max(p0.y, p1.y) + posEps;
    const f64 minQx = std::min(q0.x, q1.x) - posEps, maxQx = std::max(q0.x, q1.x) + posEps;
    const f64 minQy = std::min(q0.y, q1.y) - posEps, maxQy = std::max(q0.y, q1.y) + posEps;
    if (maxPx < minQx || maxQx < minPx || maxPy < minQy || maxQy < minPy) return false;

    const Vec2d dp = p1 - p0;
    const Vec2d dq = q1 - q0;
    const f64 d1 = cross2D(dp, q0 - p0);
    const f64 d2 = cross2D(dp, q1 - p0);
    const f64 d3 = cross2D(dq, p0 - q0);
    const f64 d4 = cross2D(dq, p1 - q0);

    if (((d1 > areaEps && d2 < -areaEps) || (d1 < -areaEps && d2 > areaEps)) &&
        ((d3 > areaEps && d4 < -areaEps) || (d3 < -areaEps && d4 > areaEps))) {
        return true;
    }
    auto onSeg = [&](Vec2d a, Vec2d b, Vec2d p, f64 c) {
        if (std::abs(c) > areaEps) return false;
        return p.x >= std::min(a.x, b.x) - posEps && p.x <= std::max(a.x, b.x) + posEps &&
               p.y >= std::min(a.y, b.y) - posEps && p.y <= std::max(a.y, b.y) + posEps;
    };
    return onSeg(p0, p1, q0, d1) || onSeg(p0, p1, q1, d2) ||
           onSeg(q0, q1, p0, d3) || onSeg(q0, q1, p1, d4);
}

bool pointInPolygon2D(Vec2d pt, std::span<const Vec2d> poly) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const Vec2d pi = poly[i];
        const Vec2d pj = poly[j];
        if (((pi.y > pt.y) != (pj.y > pt.y)) &&
            (pt.x < (pj.x - pi.x) * (pt.y - pi.y) / (pj.y - pi.y) + pi.x)) {
            inside = !inside;
        }
    }
    return inside;
}

void triangulatePlanarFace(const Placement3D& pl,
                           const std::vector<std::vector<Vec3d>>& loops3d,
                           bool sameSense,
                           CanonicalMesh& outMesh) {
    if (loops3d.empty() || loops3d[0].size() < 3) return;

    std::vector<Vec2d> outer2;
    std::vector<Vec3d> outer3 = loops3d[0];
    outer2.reserve(outer3.size());
    f64 minX = +1e30, minY = +1e30, maxX = -1e30, maxY = -1e30;
    for (const Vec3d& p : outer3) {
        const Vec3d lp = pl.toLocal(p);
        outer2.push_back({lp.x, lp.y});
        minX = std::min(minX, lp.x); maxX = std::max(maxX, lp.x);
        minY = std::min(minY, lp.y); maxY = std::max(maxY, lp.y);
    }
    if (signedArea2D(outer2) < 0.0) {
        std::reverse(outer2.begin(), outer2.end());
        std::reverse(outer3.begin(), outer3.end());
    }

    struct HoleLoop {
        std::vector<Vec2d> p2;
        std::vector<Vec3d> p3;
        size_t             rightmostIdx = 0;
        f64                maxX         = -1e30;
    };
    std::vector<HoleLoop> holes;
    for (size_t hi = 1; hi < loops3d.size(); ++hi) {
        if (loops3d[hi].size() < 3) continue;
        HoleLoop h{};
        h.p3 = loops3d[hi];
        h.p2.reserve(h.p3.size());
        for (const Vec3d& p : h.p3) {
            const Vec3d lp = pl.toLocal(p);
            h.p2.push_back({lp.x, lp.y});
            minX = std::min(minX, lp.x); maxX = std::max(maxX, lp.x);
            minY = std::min(minY, lp.y); maxY = std::max(maxY, lp.y);
        }
        if (signedArea2D(h.p2) > 0.0) { // Holes must be CW opposite to CCW outer
            std::reverse(h.p2.begin(), h.p2.end());
            std::reverse(h.p3.begin(), h.p3.end());
        }
        for (size_t hj = 0; hj < h.p2.size(); ++hj) {
            if (h.p2[hj].x > h.maxX ||
                (h.p2[hj].x == h.maxX && h.p2[hj].y < h.p2[h.rightmostIdx].y)) {
                h.maxX = h.p2[hj].x;
                h.rightmostIdx = hj;
            }
        }
        holes.push_back(std::move(h));
    }

    const f64 polyDiag = std::max(std::hypot(maxX - minX, maxY - minY), 1e-12);
    const f64 posEps   = polyDiag * 1e-9;
    const f64 areaEps  = polyDiag * polyDiag * 1e-13;
    const f64 edgeEps  = polyDiag * polyDiag * 1e-11;

    // Sort holes by descending max-X so rightmost holes bridge cleanly without crossing inner holes.
    std::sort(holes.begin(), holes.end(), [](const HoleLoop& a, const HoleLoop& b) {
        return a.maxX > b.maxX;
    });

    // Merge inner hole loops into outer polygon via mutually visible non-crossing bridge diagonals.
    for (size_t hi = 0; hi < holes.size(); ++hi) {
        const auto& hole2 = holes[hi].p2;
        const auto& hole3 = holes[hi].p3;
        const size_t nO   = outer2.size();

        auto bridgeValid = [&](size_t oi, size_t hj) -> bool {
            const Vec2d po = outer2[oi];
            const Vec2d ph = hole2[hj];
            if (length2D(po - ph) <= posEps) return true;
            const Vec2d oPrev = outer2[(oi + nO - 1) % nO];
            const Vec2d oNext = outer2[(oi + 1) % nO];
            if (!pointInCone2D(oPrev, po, oNext, ph, edgeEps)) return false;
            for (size_t e = 0; e < nO; ++e) {
                if (segmentsIntersect2D(ph, po, outer2[e], outer2[(e + 1) % nO], posEps, areaEps)) return false;
            }
            for (size_t e = 0; e < hole2.size(); ++e) {
                if (segmentsIntersect2D(ph, po, hole2[e], hole2[(e + 1) % hole2.size()], posEps, areaEps)) return false;
            }
            for (size_t k = hi + 1; k < holes.size(); ++k) {
                const auto& oh = holes[k].p2;
                for (size_t e = 0; e < oh.size(); ++e) {
                    if (segmentsIntersect2D(ph, po, oh[e], oh[(e + 1) % oh.size()], posEps, areaEps)) return false;
                }
            }
            return true;
        };

        size_t bestO = 0;
        size_t bestH = holes[hi].rightmostIdx;
        f64 bestD2 = 1e60;
        bool foundVisible = false;

        // First try bridging from the hole's rightmost vertex to the nearest visible outer vertex.
        for (size_t oi = 0; oi < nO; ++oi) {
            const f64 d2 = lengthSq2D(outer2[oi] - hole2[bestH]);
            if (d2 < bestD2 && bridgeValid(oi, bestH)) {
                bestD2 = d2;
                bestO = oi;
                foundVisible = true;
            }
        }
        // If numerical degeneracy blocked rightmost vertex, search all visible (outerIdx, holeIdx) pairs.
        if (!foundVisible) {
            for (size_t oi = 0; oi < nO; ++oi) {
                for (size_t hj = 0; hj < hole2.size(); ++hj) {
                    const f64 d2 = lengthSq2D(outer2[oi] - hole2[hj]);
                    if (d2 < bestD2 && bridgeValid(oi, hj)) {
                        bestD2 = d2;
                        bestO = oi;
                        bestH = hj;
                        foundVisible = true;
                    }
                }
            }
        }
        // Last resort if input polygon has self-touching edges: pick closest pair.
        if (!foundVisible) {
            for (size_t oi = 0; oi < nO; ++oi) {
                for (size_t hj = 0; hj < hole2.size(); ++hj) {
                    const f64 d2 = lengthSq2D(outer2[oi] - hole2[hj]);
                    if (d2 < bestD2) { bestD2 = d2; bestO = oi; bestH = hj; }
                }
            }
        }

        std::vector<Vec2d> merged2;
        std::vector<Vec3d> merged3;
        merged2.reserve(outer2.size() + hole2.size() + 2);
        merged3.reserve(outer3.size() + hole3.size() + 2);
        for (size_t i = 0; i <= bestO; ++i) { merged2.push_back(outer2[i]); merged3.push_back(outer3[i]); }
        for (size_t k = 0; k <= hole2.size(); ++k) {
            const size_t hIdx = (bestH + k) % hole2.size();
            merged2.push_back(hole2[hIdx]);
            merged3.push_back(hole3[hIdx]);
        }
        for (size_t i = bestO; i < outer2.size(); ++i) { merged2.push_back(outer2[i]); merged3.push_back(outer3[i]); }
        outer2 = std::move(merged2);
        outer3 = std::move(merged3);
    }

    const u32 baseVert = static_cast<u32>(outMesh.positions.size());
    for (const Vec3d& p : outer3) {
        outMesh.positions.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)});
    }

    std::vector<u32> idx(outer2.size());
    for (size_t i = 0; i < outer2.size(); ++i) idx[i] = static_cast<u32>(i);

    auto emitTri = [&](u32 a, u32 b, u32 c) {
        if (a == b || b == c || c == a) return;
        outMesh.indices.push_back(baseVert + a);
        outMesh.indices.push_back(baseVert + (sameSense ? b : c));
        outMesh.indices.push_back(baseVert + (sameSense ? c : b));
    };

    u32 guard = static_cast<u32>(idx.size() * 4u + 16u);
    while (idx.size() > 3 && guard-- > 0) {
        const size_t m = idx.size();

        // 0. Dissolve zero-length edges, 180° bridge spikes, or collinear interior vertices without emitting zero-area/overlapping tris.
        bool dissolved = false;
        for (size_t i = 0; i < m; ++i) {
            const u32 iPrev = idx[(i + m - 1) % m];
            const u32 iCurr = idx[i];
            const u32 iNext = idx[(i + 1) % m];
            const Vec2d a = outer2[iPrev], b = outer2[iCurr], c = outer2[iNext];
            const f64 ab2 = lengthSq2D(b - a);
            const f64 bc2 = lengthSq2D(c - b);
            const f64 ac2 = lengthSq2D(c - a);
            const f64 cr2 = cross2D(b - a, c - a);
            if (ab2 <= posEps * posEps || bc2 <= posEps * posEps || ac2 <= posEps * posEps ||
                (std::abs(cr2) <= areaEps && ((b.x - a.x) * (c.x - b.x) + (b.y - a.y) * (c.y - b.y) >= 0.0))) {
                idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
                dissolved = true;
                break;
            }
        }
        if (dissolved) continue;

        auto findBestEar = [&](f64 insideTol, bool checkEdgeCrossing) -> ptrdiff_t {
            ptrdiff_t bestPos = -1;
            f64 bestQuality   = -1.0;
            for (size_t i = 0; i < m; ++i) {
                const u32 iPrev = idx[(i + m - 1) % m];
                const u32 iCurr = idx[i];
                const u32 iNext = idx[(i + 1) % m];
                const Vec2d a = outer2[iPrev], b = outer2[iCurr], c = outer2[iNext];
                const f64 cr2 = cross2D(b - a, c - a);
                if (cr2 <= areaEps) continue;

                bool hasInside = false;
                for (size_t j = 0; j < m; ++j) {
                    const u32 vj = idx[j];
                    if (vj == iPrev || vj == iCurr || vj == iNext) continue;
                    const Vec2d p = outer2[vj];
                    if (length2D(p - a) <= posEps || length2D(p - b) <= posEps || length2D(p - c) <= posEps) continue;
                    if (pointInTri2D(p, a, b, c, insideTol)) { hasInside = true; break; }
                }
                if (hasInside) continue;

                if (checkEdgeCrossing) {
                    bool crosses = false;
                    for (size_t e = 0; e < m; ++e) {
                        const Vec2d q0 = outer2[idx[e]];
                        const Vec2d q1 = outer2[idx[(e + 1) % m]];
                        if (segmentsIntersect2D(a, c, q0, q1, posEps, areaEps)) { crosses = true; break; }
                    }
                    if (crosses) continue;
                }

                const f64 perimSq = lengthSq2D(b - a) + lengthSq2D(c - b) + lengthSq2D(a - c);
                const f64 quality = cr2 / std::max(perimSq, 1e-30);
                if (quality > bestQuality) {
                    bestQuality = quality;
                    bestPos = static_cast<ptrdiff_t>(i);
                }
            }
            return bestPos;
        };

        // Pass 1: strict ear (rejects vertices on or inside candidate ear).
        ptrdiff_t clipIdx = findBestEar(edgeEps, false);
        // Pass 2: relaxed boundary ear (allows vertices lying on shared hole-bridge seams, rejects strictly interior vertices & crossing diagonals).
        if (clipIdx < 0) clipIdx = findBestEar(-edgeEps, true);
        // Pass 3: convex non-crossing recovery (strictly cr2 > areaEps & non-crossing diagonal; NEVER emits reflex/inverted overlapping triangles).
        if (clipIdx < 0) {
            f64 bestCross = areaEps;
            for (size_t i = 0; i < m; ++i) {
                const u32 iPrev = idx[(i + m - 1) % m];
                const u32 iCurr = idx[i];
                const u32 iNext = idx[(i + 1) % m];
                const Vec2d a = outer2[iPrev], b = outer2[iCurr], c = outer2[iNext];
                const f64 cr2 = cross2D(b - a, c - a);
                if (cr2 <= bestCross) continue;
                bool crosses = false;
                for (size_t e = 0; e < m; ++e) {
                    if (segmentsIntersect2D(a, c, outer2[idx[e]], outer2[idx[(e + 1) % m]], posEps, areaEps)) {
                        crosses = true;
                        break;
                    }
                }
                if (!crosses) {
                    bestCross = cr2;
                    clipIdx = static_cast<ptrdiff_t>(i);
                }
            }
        }

        if (clipIdx < 0) break; // Remaining polygon is purely degenerate/self-collapsed; stop instead of emitting overlapping inverted triangles.

        const size_t ci = static_cast<size_t>(clipIdx);
        emitTri(idx[(ci + m - 1) % m], idx[ci], idx[(ci + 1) % m]);
        idx.erase(idx.begin() + clipIdx);
    }
    if (idx.size() == 3) {
        const f64 cr2 = cross2D(outer2[idx[1]] - outer2[idx[0]], outer2[idx[2]] - outer2[idx[0]]);
        if (cr2 > areaEps) emitTri(idx[0], idx[1], idx[2]);
    }
}

void computeAngularDomain(std::vector<f64>& angles, f64& outStart, f64& outSpan, bool& outFullWrap) {
    if (angles.empty()) {
        outFullWrap = true;
        outStart    = 0.0;
        outSpan     = 2.0 * kPiD;
        return;
    }
    for (f64& a : angles) {
        while (a < 0.0) a += 2.0 * kPiD;
        while (a >= 2.0 * kPiD) a -= 2.0 * kPiD;
    }
    std::sort(angles.begin(), angles.end());
    f64 maxGap       = 0.0;
    f64 secondMaxGap = 0.0;
    size_t gapIdx    = 0;
    for (size_t i = 0; i < angles.size(); ++i) {
        const f64 a0  = angles[i];
        const f64 a1  = (i + 1 < angles.size()) ? angles[i + 1] : (angles[0] + 2.0 * kPiD);
        const f64 gap = a1 - a0;
        if (gap > maxGap) {
            secondMaxGap = maxGap;
            maxGap       = gap;
            gapIdx       = i;
        } else if (gap > secondMaxGap) {
            secondMaxGap = gap;
        }
    }
    const bool hasDistinctGap = (angles.size() >= 10 && secondMaxGap > 1e-6 &&
                                 maxGap > std::max(0.15 * kPiD, 3.5 * secondMaxGap));
    outFullWrap = (maxGap < 0.35 * kPiD) && !hasDistinctGap;
    outStart    = outFullWrap ? 0.0 : angles[(gapIdx + 1) % angles.size()];
    outSpan     = outFullWrap ? (2.0 * kPiD) : std::max(0.0, 2.0 * kPiD - maxGap);
}

void emitParametricGrid(u32 nu, u32 nv, bool wrapU, bool flipWinding,
                        const std::vector<Vec3d>& gridPts, CanonicalMesh& outMesh,
                        const std::vector<u8>* quadActiveMask = nullptr) {
    if (nu < 2 || nv < 2 || gridPts.size() < static_cast<size_t>(nu) * nv) return;
    const u32 base = static_cast<u32>(outMesh.positions.size());
    for (const Vec3d& p : gridPts) {
        outMesh.positions.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)});
    }
    const u32 uSegs = wrapU ? nu : (nu - 1u);
    for (u32 j = 0; j + 1 < nv; ++j) {
        for (u32 i = 0; i < uSegs; ++i) {
            if (quadActiveMask) {
                const size_t qIdx = static_cast<size_t>(j) * uSegs + i;
                if (qIdx < quadActiveMask->size() && (*quadActiveMask)[qIdx] == 0u) continue;
            }
            const u32 i1 = wrapU ? ((i + 1u) % nu) : (i + 1u);
            const u32 v00 = base + j * nu + i;
            const u32 v10 = base + j * nu + i1;
            const u32 v01 = base + (j + 1u) * nu + i;
            const u32 v11 = base + (j + 1u) * nu + i1;
            if (!flipWinding) {
                outMesh.indices.push_back(v00); outMesh.indices.push_back(v10); outMesh.indices.push_back(v11);
                outMesh.indices.push_back(v00); outMesh.indices.push_back(v11); outMesh.indices.push_back(v01);
            } else {
                outMesh.indices.push_back(v00); outMesh.indices.push_back(v11); outMesh.indices.push_back(v10);
                outMesh.indices.push_back(v00); outMesh.indices.push_back(v01); outMesh.indices.push_back(v11);
            }
        }
    }
}

void tessellateAdvancedFace(const StepSceneEval& ev, const StepEntity& face, CanonicalMesh& outMesh) {
    if (face.args.size() < 4) return;
    const auto* surf = ev.getRef(face.args[2]);
    if (!surf) return;
    const bool sameSense = (face.args[3].str != "F");

    std::vector<std::vector<Vec3d>> loops;
    if (face.args[1].kind == StepVal::Kind::List) {
        for (const auto& bRef : face.args[1].list) {
            const auto* fb = ev.getRef(bRef);
            if (!fb) continue;
            auto pts = ev.sampleFaceBound(*fb);
            if (pts.size() >= 3) {
                if (fb->type == "FACE_OUTER_BOUND") loops.insert(loops.begin(), std::move(pts));
                else loops.push_back(std::move(pts));
            }
        }
    }

    if (surf->type == "PLANE") {
        const Placement3D pl = (surf->args.size() >= 2 && surf->args[1].kind == StepVal::Kind::Ref)
                                   ? ev.evalPlacement(surf->args[1].refId)
                                   : Placement3D{};
        triangulatePlanarFace(pl, loops, sameSense, outMesh);
        return;
    }

    // Gather all boundary points to infer parametric extent (u/v range) on analytic & NURBS surfaces
    std::vector<Vec3d> allPts;
    for (const auto& l : loops) allPts.insert(allPts.end(), l.begin(), l.end());

    if (surf->type == "CYLINDRICAL_SURFACE" && surf->args.size() >= 3) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 r = surf->args[2].num * ev.unitScale;
        if (r < 1e-9 || allPts.empty()) return;

        f64 zMin = +1e30, zMax = -1e30;
        std::vector<f64> angles;
        angles.reserve(allPts.size());
        for (const Vec3d& wp : allPts) {
            const Vec3d lp = pl.toLocal(wp);
            zMin = std::min(zMin, lp.z);
            zMax = std::max(zMax, lp.z);
            angles.push_back(std::atan2(lp.y, lp.x));
        }
        if (zMax - zMin < 1e-9) return;
        f64 aStart = 0.0, aSpan = 2.0 * kPiD;
        bool fullWrap = true;
        computeAngularDomain(angles, aStart, aSpan, fullWrap);
        if (!fullWrap && aSpan < 1e-6) return;

        const u32 nu = fullWrap ? 32u : std::clamp<u32>(static_cast<u32>(std::ceil(aSpan / (kPiD / 16.0))) + 1u, 4u, 33u);
        const u32 nv = 2u;
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 z = zMin + (zMax - zMin) * static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            for (u32 i = 0; i < nu; ++i) {
                const f64 t = fullWrap ? (static_cast<f64>(i) / static_cast<f64>(nu)) : (static_cast<f64>(i) / static_cast<f64>(nu - 1u));
                const f64 ang = aStart + aSpan * t;
                grid.push_back(pl.toWorld({r * std::cos(ang), r * std::sin(ang), z}));
            }
        }
        emitParametricGrid(nu, nv, fullWrap, !sameSense, grid, outMesh);
        return;
    }

    if (surf->type == "CONICAL_SURFACE" && surf->args.size() >= 4) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 r0 = surf->args[2].num * ev.unitScale;
        const f64 semiAngle = surf->args[3].num;
        if (allPts.empty()) return;
        f64 zMin = +1e30, zMax = -1e30;
        std::vector<f64> angles;
        angles.reserve(allPts.size());
        for (const Vec3d& wp : allPts) {
            const Vec3d lp = pl.toLocal(wp);
            zMin = std::min(zMin, lp.z);
            zMax = std::max(zMax, lp.z);
            if (std::hypot(lp.x, lp.y) > 1e-7) {
                angles.push_back(std::atan2(lp.y, lp.x));
            }
        }
        if (zMax - zMin < 1e-9) return;
        f64 aStart = 0.0, aSpan = 2.0 * kPiD;
        bool fullWrap = true;
        computeAngularDomain(angles, aStart, aSpan, fullWrap);
        if (!fullWrap && aSpan < 1e-6) return;

        const u32 nu = fullWrap ? 32u : std::clamp<u32>(static_cast<u32>(std::ceil(aSpan / (kPiD / 16.0))) + 1u, 4u, 33u);
        const u32 nv = 2u;
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 z = zMin + (zMax - zMin) * static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            const f64 rz = std::max(0.0, r0 + z * std::tan(semiAngle));
            for (u32 i = 0; i < nu; ++i) {
                const f64 t = fullWrap ? (static_cast<f64>(i) / static_cast<f64>(nu)) : (static_cast<f64>(i) / static_cast<f64>(nu - 1u));
                const f64 ang = aStart + aSpan * t;
                grid.push_back(pl.toWorld({rz * std::cos(ang), rz * std::sin(ang), z}));
            }
        }
        emitParametricGrid(nu, nv, fullWrap, !sameSense, grid, outMesh);
        return;
    }

    if (surf->type == "SPHERICAL_SURFACE" && surf->args.size() >= 3) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 r = surf->args[2].num * ev.unitScale;
        if (r < 1e-9) return;
        f64 phiMin = -0.5 * kPiD, phiMax = 0.5 * kPiD;
        f64 aStart = 0.0, aSpan = 2.0 * kPiD;
        bool fullWrap = true;
        if (!allPts.empty()) {
            f64 mn = +1e30, mx = -1e30;
            std::vector<f64> angles;
            angles.reserve(allPts.size());
            for (const Vec3d& wp : allPts) {
                const Vec3d lp = pl.toLocal(wp);
                const f64 p = std::asin(std::clamp(lp.z / r, -1.0, 1.0));
                mn = std::min(mn, p);
                mx = std::max(mx, p);
                if (std::hypot(lp.x, lp.y) > r * 1e-4) {
                    angles.push_back(std::atan2(lp.y, lp.x));
                }
            }
            computeAngularDomain(angles, aStart, aSpan, fullWrap);
            if (!fullWrap && aSpan < 1e-6) return;

            if (mx - mn > 0.02) {
                phiMin = mn;
                phiMax = mx;
            } else if (loops.size() == 1 && fullWrap && loops[0].size() >= 2) {
                // Single constant-latitude circle bound (e.g. hemispherical cap): use oriented loop left-hand side to select pole cap!
                const Vec3d lp0 = pl.toLocal(loops[0][0]);
                const Vec3d lp1 = pl.toLocal(loops[0][1]);
                const f64 l0 = length(lp0);
                if (l0 > 1e-9) {
                    const Vec3d nFace   = (lp0 * (1.0 / l0)) * (sameSense ? 1.0 : -1.0);
                    const Vec3d leftDir = cross(nFace, lp1 - lp0);
                    if (leftDir.z >= 0.0) { phiMin = mn; phiMax = 0.5 * kPiD; }
                    else                  { phiMin = -0.5 * kPiD; phiMax = mx; }
                }
            }
        }
        if (phiMax - phiMin < 1e-6) return;
        const u32 nu = fullWrap ? 28u : std::clamp<u32>(static_cast<u32>(std::ceil(aSpan / (kPiD / 14.0))) + 1u, 4u, 29u);
        const u32 nv = std::clamp<u32>(static_cast<u32>(std::ceil((phiMax - phiMin) / (kPiD / 14.0))) + 1u, 4u, 15u);
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 phi = phiMin + (phiMax - phiMin) * static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            const f64 cp = std::cos(phi), sp = std::sin(phi);
            for (u32 i = 0; i < nu; ++i) {
                const f64 t = fullWrap ? (static_cast<f64>(i) / static_cast<f64>(nu)) : (static_cast<f64>(i) / static_cast<f64>(nu - 1u));
                const f64 th = aStart + aSpan * t;
                grid.push_back(pl.toWorld({r * cp * std::cos(th), r * cp * std::sin(th), r * sp}));
            }
        }
        emitParametricGrid(nu, nv, fullWrap, !sameSense, grid, outMesh);
        return;
    }

    if (surf->type == "TOROIDAL_SURFACE" && surf->args.size() >= 4) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 R = surf->args[2].num * ev.unitScale;
        const f64 r = surf->args[3].num * ev.unitScale;
        if (R < 1e-9 || r < 1e-9) return;
        f64 uStart = 0.0, uSpan = 2.0 * kPiD;
        f64 vStart = 0.0, vSpan = 2.0 * kPiD;
        bool fullWrapU = true, fullWrapV = true;
        if (!allPts.empty()) {
            std::vector<f64> uAngles, vAngles;
            uAngles.reserve(allPts.size());
            vAngles.reserve(allPts.size());
            for (const Vec3d& wp : allPts) {
                const Vec3d lp = pl.toLocal(wp);
                const f64 xy = std::hypot(lp.x, lp.y);
                if (xy > 1e-7) uAngles.push_back(std::atan2(lp.y, lp.x));
                const f64 radial = xy - R;
                if (std::hypot(radial, lp.z) > r * 1e-4) {
                    vAngles.push_back(std::atan2(lp.z, radial));
                }
            }
            computeAngularDomain(uAngles, uStart, uSpan, fullWrapU);
            computeAngularDomain(vAngles, vStart, vSpan, fullWrapV);
            if ((!fullWrapU && uSpan < 1e-6) || (!fullWrapV && vSpan < 1e-6)) return;
        }
        const u32 nu = fullWrapU ? 32u : std::clamp<u32>(static_cast<u32>(std::ceil(uSpan / (kPiD / 16.0))) + 1u, 4u, 33u);
        const u32 nv = fullWrapV ? 16u : std::clamp<u32>(static_cast<u32>(std::ceil(vSpan / (kPiD / 8.0))) + 1u, 4u, 17u);
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 tv = static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            const f64 v  = fullWrapV ? (2.0 * kPiD * tv) : (vStart + vSpan * tv);
            const f64 cv = std::cos(v), sv = std::sin(v);
            for (u32 i = 0; i < nu; ++i) {
                const f64 tu = fullWrapU ? (static_cast<f64>(i) / static_cast<f64>(nu)) : (static_cast<f64>(i) / static_cast<f64>(nu - 1u));
                const f64 u  = uStart + uSpan * tu;
                grid.push_back(pl.toWorld({(R + r * cv) * std::cos(u), (R + r * cv) * std::sin(u), r * sv}));
            }
        }
        emitParametricGrid(nu, nv, fullWrapU, !sameSense, grid, outMesh);
        return;
    }

    // NURBS / B-Spline Surface (B_SPLINE_SURFACE_WITH_KNOTS + optional RATIONAL_B_SPLINE_SURFACE)
    if (surf->hasPart("B_SPLINE_SURFACE_WITH_KNOTS") || surf->hasPart("B_SPLINE_SURFACE")) {
        const auto* bss = surf->findPart("B_SPLINE_SURFACE_WITH_KNOTS");
        const auto* base = surf->findPart("B_SPLINE_SURFACE");
        const auto* src = bss ? bss : base;
        const size_t off = (surf->type == "COMPOUND") ? 0u : 1u;
        if (src && src->size() >= off + 3) {
            const f64 du = (*src)[off].num, dv = (*src)[off+1].num;
            if (du < 0 || dv < 0 || du != std::floor(du) || dv != std::floor(dv) ||
                du > std::numeric_limits<int>::max()-1.0 || dv > std::numeric_limits<int>::max()-1.0) return;
            const int degU = static_cast<int>(du);
            const int degV = static_cast<int>(dv);
            const auto& cpGridVal = (*src)[off + 2];
            if (cpGridVal.kind == StepVal::Kind::List && !cpGridVal.list.empty()) {
                const int nuCtrl = static_cast<int>(cpGridVal.list.size());
                const int nvCtrl = static_cast<int>(cpGridVal.list[0].list.size());
                if (nuCtrl >= degU + 1 && nvCtrl >= degV + 1) {
                    for (const auto& row : cpGridVal.list) if (row.kind != StepVal::Kind::List || row.list.size() != static_cast<size_t>(nvCtrl)) return;
                    std::vector<Vec3d> cps(static_cast<size_t>(nuCtrl) * nvCtrl);
                    std::vector<f64> wts(static_cast<size_t>(nuCtrl) * nvCtrl, 1.0);
                    for (int iu = 0; iu < nuCtrl; ++iu) {
                        for (int iv = 0; iv < nvCtrl && iv < static_cast<int>(cpGridVal.list[iu].list.size()); ++iv) {
                            const auto& pv = cpGridVal.list[iu].list[iv];
                            if (pv.kind == StepVal::Kind::Ref) ev.evalPoint(pv.refId, cps[static_cast<size_t>(iu) * nvCtrl + iv]);
                        }
                    }
                    if (const auto* rbs = surf->findPart("RATIONAL_B_SPLINE_SURFACE"); rbs && !rbs->empty() && (*rbs)[0].kind == StepVal::Kind::List) {
                        for (int iu = 0; iu < std::min(nuCtrl, static_cast<int>((*rbs)[0].list.size())); ++iu) {
                            const auto& row = (*rbs)[0].list[iu].list;
                            for (int iv = 0; iv < std::min(nvCtrl, static_cast<int>(row.size())); ++iv) {
                                wts[static_cast<size_t>(iu) * nvCtrl + iv] = std::max(row[iv].num, 1e-6);
                            }
                        }
                    }
                    auto makeUniformClamped = [](int deg, int n) {
                        std::vector<f64> k;
                        for (int i = 0; i <= deg; ++i) k.push_back(0.0);
                        const int mid = n - deg - 1;
                        for (int i = 1; i <= mid; ++i) k.push_back(static_cast<f64>(i) / static_cast<f64>(mid + 1));
                        for (int i = 0; i <= deg; ++i) k.push_back(1.0);
                        return k;
                    };
                    std::vector<f64> knotsU = makeUniformClamped(degU, nuCtrl);
                    std::vector<f64> knotsV = makeUniformClamped(degV, nvCtrl);
                    if (const auto* kwk = surf->findPart("B_SPLINE_SURFACE_WITH_KNOTS")) {
                        const size_t kBase = (surf->type == "COMPOUND") ? 0u : (off + 7u);
                        if (kBase + 3 < kwk->size()) {
                            auto unpackK = [&](size_t mi, size_t ki, int deg, int nc, std::vector<f64>& dst) {
                                if ((*kwk)[mi].kind != StepVal::Kind::List || (*kwk)[ki].kind != StepVal::Kind::List) return;
                                std::vector<f64> tmp;
                                const auto& ms = (*kwk)[mi].list;
                                const auto& vs = (*kwk)[ki].list;
                                for (size_t i = 0; i < std::min(ms.size(), vs.size()); ++i) {
                                    const int m = static_cast<int>(std::clamp(ms[i].num, 1.0, 16.0));
                                    for (int r = 0; r < m; ++r) tmp.push_back(vs[i].num);
                                }
                                if (static_cast<int>(tmp.size()) >= nc + deg + 1) dst = std::move(tmp);
                            };
                            unpackK(kBase + 0, kBase + 2, degU, nuCtrl, knotsU);
                            unpackK(kBase + 1, kBase + 3, degV, nvCtrl, knotsV);
                        }
                    }

                    const f64 u0 = knotsU[static_cast<size_t>(degU)], u1 = knotsU[static_cast<size_t>(nuCtrl)];
                    const f64 v0 = knotsV[static_cast<size_t>(degV)], v1 = knotsV[static_cast<size_t>(nvCtrl)];
                    if (u1 - u0 <= 1e-12 || v1 - v0 <= 1e-12) return;

                    std::vector<f64> bU, bV;
                    auto evalNurbs = [&](f64 u, f64 v) -> Vec3d {
                        evalBSplineBasis(degU, u, knotsU, nuCtrl, bU);
                        evalBSplineBasis(degV, v, knotsV, nvCtrl, bV);
                        Vec3d numP{0.0, 0.0, 0.0};
                        f64 den = 0.0;
                        for (int iu = 0; iu < nuCtrl; ++iu) {
                            if (bU[static_cast<size_t>(iu)] == 0.0) continue;
                            for (int iv = 0; iv < nvCtrl; ++iv) {
                                const f64 w = bU[static_cast<size_t>(iu)] * bV[static_cast<size_t>(iv)] * wts[static_cast<size_t>(iu) * nvCtrl + iv];
                                numP = numP + cps[static_cast<size_t>(iu) * nvCtrl + iv] * w;
                                den += w;
                            }
                        }
                        return den > 1e-12 ? (numP * (1.0 / den)) : Vec3d{0.0, 0.0, 0.0};
                    };

                    f64 uEval0 = u0, uEval1 = u1;
                    f64 vEval0 = v0, vEval1 = v1;
                    std::vector<std::vector<Vec2d>> uvLoops;
                    bool useUvQuadMask = false;

                    // Bound NURBS evaluation domain by FACE_BOUND 3D trim loops when present.
                    if (!loops.empty()) {
                        constexpr u32 kCoarse = 17u;
                        std::vector<Vec3d> coarse(kCoarse * kCoarse);
                        Vec3d bbMin{+1e30, +1e30, +1e30}, bbMax{-1e30, -1e30, -1e30};
                        for (u32 cj = 0; cj < kCoarse; ++cj) {
                            const f64 cv = v0 + (v1 - v0) * static_cast<f64>(cj) / static_cast<f64>(kCoarse - 1u);
                            for (u32 ci = 0; ci < kCoarse; ++ci) {
                                const f64 cu = u0 + (u1 - u0) * static_cast<f64>(ci) / static_cast<f64>(kCoarse - 1u);
                                const Vec3d sp = evalNurbs(cu, cv);
                                coarse[cj * kCoarse + ci] = sp;
                                bbMin = {std::min(bbMin.x, sp.x), std::min(bbMin.y, sp.y), std::min(bbMin.z, sp.z)};
                                bbMax = {std::max(bbMax.x, sp.x), std::max(bbMax.y, sp.y), std::max(bbMax.z, sp.z)};
                            }
                        }
                        const f64 surfDiag = std::max(length(bbMax - bbMin), 1e-9);
                        f64 seamDiffU = 0.0, seamDiffV = 0.0;
                        for (u32 k = 0; k < kCoarse; ++k) {
                            seamDiffU = std::max(seamDiffU, length(coarse[k * kCoarse + 0] - coarse[k * kCoarse + (kCoarse - 1u)]));
                            seamDiffV = std::max(seamDiffV, length(coarse[0 * kCoarse + k] - coarse[(kCoarse - 1u) * kCoarse + k]));
                        }
                        const bool closedU = (seamDiffU <= surfDiag * 1e-4);
                        const bool closedV = (seamDiffV <= surfDiag * 1e-4);

                        if (!closedU && !closedV) {
                            f64 uMin = +1e30, uMax = -1e30;
                            f64 vMin = +1e30, vMax = -1e30;
                            f64 maxErr = 0.0;
                            const f64 epsU = (u1 - u0) * 1e-5;
                            const f64 epsV = (v1 - v0) * 1e-5;

                            uvLoops.reserve(loops.size());
                            for (const auto& l3 : loops) {
                                std::vector<Vec2d> l2;
                                l2.reserve(l3.size());
                                for (const Vec3d& wp : l3) {
                                    u32 bestI = 0, bestJ = 0;
                                    f64 bestD2 = 1e60;
                                    for (u32 cj = 0; cj < kCoarse; ++cj) {
                                        for (u32 ci = 0; ci < kCoarse; ++ci) {
                                            const Vec3d d = coarse[cj * kCoarse + ci] - wp;
                                            const f64 d2 = dot(d, d);
                                            if (d2 < bestD2) { bestD2 = d2; bestI = ci; bestJ = cj; }
                                        }
                                    }
                                    f64 u = u0 + (u1 - u0) * static_cast<f64>(bestI) / static_cast<f64>(kCoarse - 1u);
                                    f64 v = v0 + (v1 - v0) * static_cast<f64>(bestJ) / static_cast<f64>(kCoarse - 1u);
                                    for (int it = 0; it < 4; ++it) {
                                        const Vec3d sp = evalNurbs(u, v);
                                        const Vec3d r  = wp - sp;
                                        if (dot(r, r) <= 1e-18) break;
                                        const f64 ua = std::max(u0, u - epsU), ub = std::min(u1, u + epsU);
                                        const f64 va = std::max(v0, v - epsV), vb = std::min(v1, v + epsV);
                                        const Vec3d su = (evalNurbs(ub, v) - evalNurbs(ua, v)) * (1.0 / std::max(ub - ua, 1e-15));
                                        const Vec3d sv = (evalNurbs(u, vb) - evalNurbs(u, va)) * (1.0 / std::max(vb - va, 1e-15));
                                        const f64 a11 = dot(su, su) + 1e-14;
                                        const f64 a12 = dot(su, sv);
                                        const f64 a22 = dot(sv, sv) + 1e-14;
                                        const f64 b1  = dot(su, r);
                                        const f64 b2  = dot(sv, r);
                                        const f64 det = a11 * a22 - a12 * a12;
                                        if (std::abs(det) <= 1e-24) break;
                                        const f64 stepU = std::clamp((a22 * b1 - a12 * b2) / det, -0.25 * (u1 - u0), 0.25 * (u1 - u0));
                                        const f64 stepV = std::clamp((a11 * b2 - a12 * b1) / det, -0.25 * (v1 - v0), 0.25 * (v1 - v0));
                                        u = std::clamp(u + stepU, u0, u1);
                                        v = std::clamp(v + stepV, v0, v1);
                                    }
                                    maxErr = std::max(maxErr, length(wp - evalNurbs(u, v)));
                                    uMin = std::min(uMin, u); uMax = std::max(uMax, u);
                                    vMin = std::min(vMin, v); vMax = std::max(vMax, v);
                                    l2.push_back({u, v});
                                }
                                uvLoops.push_back(std::move(l2));
                            }

                            if (maxErr <= std::max(surfDiag * 0.025, 1e-5) &&
                                (uMax - uMin) >= (u1 - u0) * 1e-5 &&
                                (vMax - vMin) >= (v1 - v0) * 1e-5) {
                                uEval0 = uMin; uEval1 = uMax;
                                vEval0 = vMin; vEval1 = vMax;
                                const f64 boxArea = (uEval1 - uEval0) * (vEval1 - vEval0);
                                const f64 outerArea = std::abs(signedArea2D(uvLoops[0]));
                                if (uvLoops.size() > 1 || (outerArea > boxArea * 1e-4 && outerArea < boxArea * 0.92)) {
                                    useUvQuadMask = true;
                                }
                            }
                        }
                    }

                    u32 sU = std::clamp<u32>(static_cast<u32>(nuCtrl * 4), 8u, 32u);
                    u32 sV = std::clamp<u32>(static_cast<u32>(nvCtrl * 4), 8u, 32u);
                    if (useUvQuadMask) {
                        sU = std::max(sU, 24u);
                        sV = std::max(sV, 24u);
                    }
                    std::vector<Vec3d> grid;
                    grid.reserve(static_cast<size_t>(sU) * sV);
                    for (u32 j = 0; j < sV; ++j) {
                        const f64 v = vEval0 + (vEval1 - vEval0) * static_cast<f64>(j) / static_cast<f64>(sV - 1u);
                        evalBSplineBasis(degV, v, knotsV, nvCtrl, bV);
                        for (u32 i = 0; i < sU; ++i) {
                            const f64 u = uEval0 + (uEval1 - uEval0) * static_cast<f64>(i) / static_cast<f64>(sU - 1u);
                            evalBSplineBasis(degU, u, knotsU, nuCtrl, bU);
                            Vec3d numP{0, 0, 0};
                            f64 den = 0.0;
                            for (int iu = 0; iu < nuCtrl; ++iu) {
                                if (bU[iu] == 0.0) continue;
                                for (int iv = 0; iv < nvCtrl; ++iv) {
                                    const f64 w = bU[iu] * bV[iv] * wts[static_cast<size_t>(iu) * nvCtrl + iv];
                                    numP = numP + cps[static_cast<size_t>(iu) * nvCtrl + iv] * w;
                                    den += w;
                                }
                            }
                            grid.push_back(den > 1e-12 ? (numP * (1.0 / den)) : Vec3d{0, 0, 0});
                        }
                    }

                    std::vector<u8> quadMask;
                    if (useUvQuadMask && !uvLoops.empty()) {
                        const u32 uSegs = sU - 1u;
                        const u32 vSegs = sV - 1u;
                        quadMask.assign(static_cast<size_t>(uSegs) * vSegs, 0u);
                        for (u32 j = 0; j < vSegs; ++j) {
                            const f64 vc = vEval0 + (vEval1 - vEval0) * (static_cast<f64>(j) + 0.5) / static_cast<f64>(vSegs);
                            for (u32 i = 0; i < uSegs; ++i) {
                                const f64 uc = uEval0 + (uEval1 - uEval0) * (static_cast<f64>(i) + 0.5) / static_cast<f64>(uSegs);
                                bool active = pointInPolygon2D({uc, vc}, uvLoops[0]);
                                for (size_t h = 1; active && h < uvLoops.size(); ++h) {
                                    if (pointInPolygon2D({uc, vc}, uvLoops[h])) active = false;
                                }
                                quadMask[static_cast<size_t>(j) * uSegs + i] = active ? 1u : 0u;
                            }
                        }
                    }
                    emitParametricGrid(sU, sV, false, !sameSense, grid, outMesh, useUvQuadMask ? &quadMask : nullptr);
                    return;
                }
            }
        }
    }

    // Fallback for any other surface type: fan-triangulate its sampled outer boundary loop so geometry is never dropped!
    if (!loops.empty() && loops[0].size() >= 3) {
        Vec3d centroid{0, 0, 0};
        for (const Vec3d& p : loops[0]) centroid = centroid + p;
        centroid = centroid * (1.0 / static_cast<f64>(loops[0].size()));
        Vec3d fn = cross(loops[0][1] - loops[0][0], loops[0][2] - loops[0][0]);
        if (length(fn) < 1e-9) fn = {0, 1, 0};
        else fn = normalize(fn);
        Placement3D pl{};
        pl.origin = centroid;
        pl.zAxis  = fn;
        const Vec3d ref = (std::abs(fn.x) < 0.8) ? Vec3d{1, 0, 0} : Vec3d{0, 1, 0};
        pl.xAxis = normalize(cross(ref, fn));
        pl.yAxis = normalize(cross(fn, pl.xAxis));
        triangulatePlanarFace(pl, loops, sameSense, outMesh);
    }
}

bool weldAndFinalizeMesh(CanonicalMesh& cm) {
    if (cm.indices.size() % 3 || cm.positions.size() >= kInvalidU32) return false;
    for (u32 index : cm.indices) if (index >= cm.positions.size()) return false;
    for (const Vec3f p : cm.positions) if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    if (cm.positions.empty() || cm.indices.size() < 3) return true;
    // Spatial weld within 1e-5 m so B-Rep faces share logical vertices for crisp 44° crease normals!
    struct VKey {
        u64 x, y, z;
        bool exact;
        bool operator==(const VKey&) const = default;
    };
    struct VKeyHash {
        size_t operator()(const VKey& k) const noexcept {
            return static_cast<size_t>((k.x * 73856093ull) ^ (k.y * 19349663ull) ^ (k.z * 83492791ull) ^ static_cast<u64>(k.exact));
        }
    };
    std::unordered_map<VKey, u32, VKeyHash> map;
    std::vector<Vec3f> newPos;
    std::vector<u32> remap(cm.positions.size());
    constexpr f64 kScale = 100000.0; // 0.01 mm weld tolerance
    for (size_t i = 0; i < cm.positions.size(); ++i) {
        const Vec3f& p = cm.positions[i];
        constexpr f64 safeQuant = static_cast<f64>(std::numeric_limits<i64>::max()) / (2.0 * kScale);
        const bool exact = std::max({std::abs(static_cast<f64>(p.x)), std::abs(static_cast<f64>(p.y)), std::abs(static_cast<f64>(p.z))}) > safeQuant;
        auto keyCoord = [&](f32 v) -> u64 { return exact ? static_cast<u64>(std::bit_cast<u32>(v == 0 ? 0.0f : v)) : static_cast<u64>(std::llround(v * kScale)); };
        const VKey key{keyCoord(p.x), keyCoord(p.y), keyCoord(p.z), exact};
        auto it = map.find(key);
        if (it != map.end()) {
            remap[i] = it->second;
        } else {
            const u32 ni = static_cast<u32>(newPos.size());
            newPos.push_back(p);
            map.emplace(key, ni);
            remap[i] = ni;
        }
    }
    std::vector<u32> cleanIdx;
    cleanIdx.reserve(cm.indices.size());
    for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
        const u32 a = remap[cm.indices[t + 0]];
        const u32 b = remap[cm.indices[t + 1]];
        const u32 c = remap[cm.indices[t + 2]];
        if (a != b && b != c && c != a) {
            cleanIdx.push_back(a); cleanIdx.push_back(b); cleanIdx.push_back(c);
        }
    }
    cm.positions = std::move(newPos);
    cm.indices   = std::move(cleanIdx);
    // Transform STEP CAD Z-up coordinates (X, Y, Z) -> Frame Y-up (X, Z, -Y), det=+1 (index.html:42086, BUG-P027).
    for (Vec3f& p : cm.positions) {
        const f32 sx = p.x, sy = p.y, sz = p.z;
        p = {sx, sz, -sy};
    }
    cm.computeCreaseNormals();
    cm.recomputeBounds();
    return finiteImportMeshMetrics(cm);
}

bool isGeometricShapeRep(const StepEntity& rep) {
    return rep.hasPart("SHAPE_REPRESENTATION") ||
           rep.hasPart("ADVANCED_BREP_SHAPE_REPRESENTATION") ||
           rep.hasPart("MANIFOLD_SURFACE_SHAPE_REPRESENTATION") ||
           rep.hasPart("FACETED_BREP_SHAPE_REPRESENTATION") ||
           rep.hasPart("GEOMETRICALLY_BOUNDED_SURFACE_SHAPE_REPRESENTATION") ||
           rep.hasPart("GEOMETRICALLY_BOUNDED_WIREFRAME_SHAPE_REPRESENTATION") ||
           rep.hasPart("TESSELLATED_SHAPE_REPRESENTATION") ||
           rep.hasPart("CSG_SHAPE_REPRESENTATION");
}

bool isDraughtingOrPresentationRep(const StepEntity& rep) {
    return rep.hasPart("DRAUGHTING_MODEL") ||
           rep.hasPart("MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION") ||
           rep.hasPart("PRESENTATION_REPRESENTATION") ||
           rep.hasPart("PRESENTATION_VIEW") ||
           rep.hasPart("DEFINITIONAL_REPRESENTATION");
}

const std::vector<StepVal>* repItemsList(const StepEntity& rep) {
    if (rep.type != "COMPOUND") {
        if (rep.args.size() >= 2 && rep.args[1].kind == StepVal::Kind::List) return &rep.args[1].list;
        return nullptr;
    }
    if (const auto* rp = rep.findPart("REPRESENTATION"); rp && rp->size() >= 2 && (*rp)[1].kind == StepVal::Kind::List) {
        return &(*rp)[1].list;
    }
    for (const auto& [k, v] : rep.parts) {
        if (k.find("REPRESENTATION") != std::string::npos && v.size() >= 2 && v[1].kind == StepVal::Kind::List) {
            return &v[1].list;
        }
    }
    return nullptr;
}

std::string repNameString(const StepEntity& rep) {
    if (rep.type != "COMPOUND") {
        return (!rep.args.empty() && rep.args[0].kind == StepVal::Kind::String) ? rep.args[0].str : std::string{};
    }
    if (const auto* rp = rep.findPart("REPRESENTATION"); rp && !rp->empty() && (*rp)[0].kind == StepVal::Kind::String) {
        return (*rp)[0].str;
    }
    return {};
}

Mat4d placementToMat4d(const Placement3D& pl) {
    Mat4d m = Mat4d::identity();
    m.m[0]  = pl.xAxis.x;  m.m[1]  = pl.xAxis.y;  m.m[2]  = pl.xAxis.z;
    m.m[4]  = pl.yAxis.x;  m.m[5]  = pl.yAxis.y;  m.m[6]  = pl.yAxis.z;
    m.m[8]  = pl.zAxis.x;  m.m[9]  = pl.zAxis.y;  m.m[10] = pl.zAxis.z;
    m.m[12] = pl.origin.x; m.m[13] = pl.origin.y; m.m[14] = pl.origin.z;
    return m;
}

bool evalTargetTransformMat4d(const StepSceneEval& ev, u32 targId, Mat4d& outMat) {
    const auto* te = ev.get(targId);
    if (!te) return false;
    if (te->type == "AXIS2_PLACEMENT_3D") {
        outMat = placementToMat4d(ev.evalPlacement(targId));
        return true;
    }
    if (te->type == "CARTESIAN_TRANSFORMATION_OPERATOR_3D" ||
        te->type == "CARTESIAN_TRANSFORMATION_OPERATOR_3D_NON_UNIFORM" ||
        te->hasPart("CARTESIAN_TRANSFORMATION_OPERATOR_3D")) {
        Vec3d origin{0.0, 0.0, 0.0};
        Vec3d u1{1.0, 0.0, 0.0};
        Vec3d u2{0.0, 1.0, 0.0};
        Vec3d u3{0.0, 0.0, 1.0};
        f64 sx = 1.0, sy = 1.0, sz = 1.0;

        if (te->type != "COMPOUND") {
            if (te->args.size() < 5 || te->args[4].kind != StepVal::Kind::Ref || !ev.evalPoint(te->args[4].refId, origin)) {
                return false;
            }
            const bool has1 = (te->args[2].kind == StepVal::Kind::Ref && ev.evalDirection(te->args[2].refId, u1));
            bool has2       = (te->args[3].kind == StepVal::Kind::Ref && ev.evalDirection(te->args[3].refId, u2));
            if (!has1) u1 = {1.0, 0.0, 0.0};
            if (has2) {
                u2 = u2 - u1 * dot(u2, u1);
                if (length(u2) < 1e-9) has2 = false;
                else u2 = normalize(u2);
            }
            if (!has2) {
                const Vec3d ref = (std::abs(u1.z) < 0.8) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{0.0, 1.0, 0.0};
                u2 = normalize(cross(ref, u1));
            }
            if (te->args.size() >= 7 && te->args[6].kind == StepVal::Kind::Ref && ev.evalDirection(te->args[6].refId, u3)) {
                u3 = u3 - u1 * dot(u3, u1) - u2 * dot(u3, u2);
                u3 = (length(u3) > 1e-9) ? normalize(u3) : normalize(cross(u1, u2));
            } else {
                u3 = normalize(cross(u1, u2));
            }
            if (te->args.size() >= 6 && te->args[5].kind == StepVal::Kind::Number && std::isfinite(te->args[5].num) && std::abs(te->args[5].num) > 1e-9) {
                sx = sy = sz = te->args[5].num;
            }
            if (te->type == "CARTESIAN_TRANSFORMATION_OPERATOR_3D_NON_UNIFORM") {
                if (te->args.size() >= 8 && te->args[7].kind == StepVal::Kind::Number && std::isfinite(te->args[7].num) && std::abs(te->args[7].num) > 1e-9) sy = te->args[7].num;
                if (te->args.size() >= 9 && te->args[8].kind == StepVal::Kind::Number && std::isfinite(te->args[8].num) && std::abs(te->args[8].num) > 1e-9) sz = te->args[8].num;
            }
        } else {
            const auto* base = te->findPart("CARTESIAN_TRANSFORMATION_OPERATOR");
            const auto* op3d = te->findPart("CARTESIAN_TRANSFORMATION_OPERATOR_3D");
            if (!base || base->size() < 3 || (*base)[2].kind != StepVal::Kind::Ref || !ev.evalPoint((*base)[2].refId, origin)) {
                return false;
            }
            const bool has1 = ((*base)[0].kind == StepVal::Kind::Ref && ev.evalDirection((*base)[0].refId, u1));
            bool has2       = ((*base)[1].kind == StepVal::Kind::Ref && ev.evalDirection((*base)[1].refId, u2));
            if (!has1) u1 = {1.0, 0.0, 0.0};
            if (has2) {
                u2 = u2 - u1 * dot(u2, u1);
                if (length(u2) < 1e-9) has2 = false;
                else u2 = normalize(u2);
            }
            if (!has2) {
                const Vec3d ref = (std::abs(u1.z) < 0.8) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{0.0, 1.0, 0.0};
                u2 = normalize(cross(ref, u1));
            }
            if (op3d && !op3d->empty() && (*op3d)[0].kind == StepVal::Kind::Ref && ev.evalDirection((*op3d)[0].refId, u3)) {
                u3 = u3 - u1 * dot(u3, u1) - u2 * dot(u3, u2);
                u3 = (length(u3) > 1e-9) ? normalize(u3) : normalize(cross(u1, u2));
            } else {
                u3 = normalize(cross(u1, u2));
            }
            if (base->size() >= 4 && (*base)[3].kind == StepVal::Kind::Number && std::isfinite((*base)[3].num) && std::abs((*base)[3].num) > 1e-9) {
                sx = sy = sz = (*base)[3].num;
            }
        }

        outMat = Mat4d::identity();
        outMat.m[0]  = u1.x * sx; outMat.m[1]  = u1.y * sx; outMat.m[2]  = u1.z * sx;
        outMat.m[4]  = u2.x * sy; outMat.m[5]  = u2.y * sy; outMat.m[6]  = u2.z * sy;
        outMat.m[8]  = u3.x * sz; outMat.m[9]  = u3.y * sz; outMat.m[10] = u3.z * sz;
        outMat.m[12] = origin.x;  outMat.m[13] = origin.y;  outMat.m[14] = origin.z;
        return true;
    }
    return false;
}

// Converts a 3D STEP Z-up affine transform (X, Y, Z) to Frame Y-up (X, Z, -Y): T_frame = C * T_step * C^{-1}
Mat4d stepTransformToFrameYUp(const Mat4d& stepM) {
    Mat4d c = Mat4d::identity();
    c.m[0] = 1.0; c.m[1] = 0.0;  c.m[2]  = 0.0;
    c.m[4] = 0.0; c.m[5] = 0.0;  c.m[6]  = -1.0;
    c.m[8] = 0.0; c.m[9] = 1.0;  c.m[10] = 0.0;

    Mat4d cInv = Mat4d::identity();
    cInv.m[0] = 1.0; cInv.m[1] = 0.0; cInv.m[2]  = 0.0;
    cInv.m[4] = 0.0; cInv.m[5] = 0.0; cInv.m[6]  = 1.0;
    cInv.m[8] = 0.0; cInv.m[9] = -1.0; cInv.m[10] = 0.0;

    return Mat4d::mulAffine(c, Mat4d::mulAffine(stepM, cInv));
}

bool isIdentityMat4d(const Mat4d& m, f64 eps = 1e-9) {
    const Mat4d id = Mat4d::identity();
    for (int i = 0; i < 16; ++i) {
        if (std::abs(m.m[i] - id.m[i]) > eps) return false;
    }
    return true;
}

void expandBoundsTransformed(Aabb3f& dst, const Aabb3f& localBounds, const Mat4d& world) {
    if (localBounds.min.x > localBounds.max.x) return;
    const f64 xs[2] = {localBounds.min.x, localBounds.max.x};
    const f64 ys[2] = {localBounds.min.y, localBounds.max.y};
    const f64 zs[2] = {localBounds.min.z, localBounds.max.z};
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            for (int iz = 0; iz < 2; ++iz) {
                const Vec3d wp = world.transformPoint({xs[ix], ys[iy], zs[iz]});
                dst.expand({static_cast<f32>(wp.x), static_cast<f32>(wp.y), static_cast<f32>(wp.z)});
            }
        }
    }
}

} // namespace

static bool importStepBytesImpl(std::span<const u8> bytes,
                     const std::string& name,
                     SceneStore& scene,
                     std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs,
                     MeshImportResult& outResult,
                     bool merge,
                     std::string* outError,
                     size_t meshBase) {
    outResult = MeshImportResult{};
    if (bytes.empty()) {
        if (outError) *outError = "Empty STEP input";
        return false;
    }

    std::string_view src(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    // Unified Phase 5b-2 Web-Contract STEP Path:
    // Use shared portable C++23 parseStepWeb (exact cubic Bezier fitting + surface_builder::buildSplineCell)
    // for all standard ISO 10303-21 B-Rep STEP files, matching PWA triangles/bounds/volumes 1:1.
    // Desktop-extended constructs (MAPPED_ITEM assemblies, AP242 TRIANGULATED_FACE/TESSELLATED_SHELL,
    // POLY_LOOP, or minimal unit-test STEP payloads without FILE_SCHEMA/GLOBAL_UNIT_ASSIGNED_CONTEXT)
    // continue through the extended desktop handler below.
    {
        auto hasTokenCI = [&](std::string_view tok) -> bool {
            if (tok.size() > src.size()) return false;
            for (size_t i = 0; i + tok.size() <= src.size(); ++i) {
                bool eq = true;
                for (size_t j = 0; j < tok.size(); ++j) {
                    const unsigned char a = static_cast<unsigned char>(src[i + j]);
                    const unsigned char b = static_cast<unsigned char>(tok[j]);
                    if (std::toupper(a) != b) { eq = false; break; }
                }
                if (eq) return true;
            }
            return false;
        };
        const bool hasDesktopExt =
            hasTokenCI("MAPPED_ITEM") || hasTokenCI("TRIANGULATED_FACE") ||
            hasTokenCI("TESSELLATED_SHELL") || hasTokenCI("POLY_LOOP") ||
            hasTokenCI("ADVANCED_FACE('',(),");
        const bool hasWebPrereqs =
            hasTokenCI("FILE_SCHEMA") && hasTokenCI("GLOBAL_UNIT_ASSIGNED_CONTEXT") &&
            (hasTokenCI("MANIFOLD_SOLID_BREP") || hasTokenCI("BREP_WITH_VOIDS") ||
             hasTokenCI("SHELL_BASED_SURFACE_MODEL") || hasTokenCI("FACE_BASED_SURFACE_MODEL"));
        if (!hasDesktopExt && hasWebPrereqs) {
            ParsedStepScene parsed{};
            std::string webErr;
            StepDecodeOptions opts{};
            opts.rejectAssemblies = true;
            if (!parseStepWeb(bytes, parsed, &webErr, opts)) {
                if (outError) *outError = webErr.empty() ? "Invalid STEP file" : webErr;
                return false;
            }
            if (!merge) { scene.clear(); meshes.clear(); }
            HistoryEntry mergeHist{};
            mergeHist.label = "Import STEP";
            Aabb3f totalBounds{};
            for (const auto& sp : parsed.parts) {
                CanonicalMesh cm{};
                cm.name = sp.name.empty() ? (name.empty() ? "STEP" : name) : sp.name;
                const size_t vc = sp.vertices.size() / 3u;
                cm.positions.resize(vc);
                for (size_t v = 0; v < vc; ++v) {
                    const f64 x = static_cast<f64>(sp.vertices[v * 3u + 0u]) * 0.001;
                    const f64 y = static_cast<f64>(sp.vertices[v * 3u + 1u]) * 0.001;
                    const f64 z = static_cast<f64>(sp.vertices[v * 3u + 2u]) * 0.001;
                    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                        if (outError) *outError = "STEP vertex outside finite Float32 range";
                        return false;
                    }
                    cm.positions[v] = {static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)};
                }
                cm.indices = sp.indices;
                cm.creaseAngleDeg = 44.0f;
                cm.computeCreaseNormals();
                cm.recomputeBounds();
                if (meshes.size() >= kInvalidU32 - meshBase) {
                    if (outError) *outError = "Too many imported STEP meshes";
                    return false;
                }
                const u32 mIdx = static_cast<u32>(meshBase + meshes.size());
                const BoundingSphere4f sph = cm.sphere;
                totalBounds.expand(cm.bounds.min);
                totalBounds.expand(cm.bounds.max);
                const std::string entName = cm.name;
                meshes.push_back(std::move(cm));

                EntityCreateDesc md{};
                md.guid        = nextImportGuid();
                md.name        = entName;
                md.kind        = EntityKind::Mesh;
                md.parent      = EntityId::invalid();
                md.meshIndex   = mIdx;
                md.localSphere = sph;
                const EntityId eid = scene.createEntity(md);
                if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
                outResult.rootEntities.push_back(eid);
                ++outResult.importedEntities;
                ++outResult.importedMeshes;
            }
            if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
            scene.evaluateHierarchy(jobs);
            outResult.worldBounds = totalBounds;
            return outResult.importedMeshes > 0u;
        }
    }
    std::unordered_map<u32, StepEntity> ents;
    StepParser parser(src);
    if (!parser.parseDataSection(ents) || ents.empty()) {
        if (outError) *outError = "Invalid STEP file: no DATA entities found";
        return false;
    }

    StepSceneEval ev{ents, 0.001};
    ev.unitScale = ev.detectUnitScale();
    auto fail = [&](const char* reason) { if (outError) *outError = reason; return false; };
    // Any dangling reference is a corrupt document, including a bad face beside
    // a valid one. Bound point indirections separately; general STEP metadata
    // may legitimately have cyclic references.
    auto validValue = [&](const auto& self, const StepVal& v) -> bool {
        if (v.kind == StepVal::Kind::Ref && !ents.contains(v.refId)) return false;
        for (const auto& child : v.list) if (!self(self, child)) return false;
        return true;
    };
    std::vector<u32> entityOrder;
    entityOrder.reserve(ents.size());
    bool anyMappedItemEntity = false;
    for (const auto& [id, e] : ents) {
        entityOrder.push_back(id);
        if (e.type == "MAPPED_ITEM" || e.hasPart("MAPPED_ITEM")) anyMappedItemEntity = true;
        for (const auto& v : e.args) if (!validValue(validValue, v)) return fail("Invalid STEP reference");
        for (const auto& part : e.parts) for (const auto& v : part.second) if (!validValue(validValue, v)) return fail("Invalid STEP reference");
        if (e.type == "CARTESIAN_POINT" || e.type == "VERTEX_POINT") { Vec3d p{}; if (!ev.evalPoint(id,p)) return fail("Invalid STEP point or cyclic point reference"); }
    }
    std::sort(entityOrder.begin(), entityOrder.end());

    // Validate MAPPED_ITEM usage and build representation assembly DAG when present.
    std::unordered_map<u32, bool> mappedItemInGeomRep;
    std::unordered_set<u32>       mappedItemInDraughtingRep;
    for (u32 id : entityOrder) {
        const auto& e = ents.at(id);
        const auto* items = repItemsList(e);
        if (!items) continue;
        const bool isGeom = isGeometricShapeRep(e);
        const bool isDrw  = isDraughtingOrPresentationRep(e);
        for (const auto& iv : *items) {
            if (iv.kind != StepVal::Kind::Ref) continue;
            const auto* itemEnt = ev.get(iv.refId);
            if (!itemEnt || (itemEnt->type != "MAPPED_ITEM" && !itemEnt->hasPart("MAPPED_ITEM"))) continue;
            if (isGeom) mappedItemInGeomRep[iv.refId] = true;
            if (isDrw)  mappedItemInDraughtingRep.insert(iv.refId);
        }
    }

    if (anyMappedItemEntity) {
        for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
            if (e.type != "MAPPED_ITEM" && !e.hasPart("MAPPED_ITEM")) continue;
            const auto* miArgs = e.findPart("MAPPED_ITEM");
            if (!miArgs) continue;
            const size_t off = (e.type == "COMPOUND") ? 0u : 1u; // Standalone has name at [0]
            if (miArgs->size() < off + 2 ||
                (*miArgs)[off].kind != StepVal::Kind::Ref ||
                (*miArgs)[off + 1].kind != StepVal::Kind::Ref) {
                return fail("Invalid STEP MAPPED_ITEM arguments");
            }
            if (mappedItemInDraughtingRep.contains(id) || !mappedItemInGeomRep[id]) {
                return fail("Unsupported STEP draughting or unplaced mapped item");
            }
            const auto* rm = ev.get((*miArgs)[off].refId);
            if (!rm || rm->type != "REPRESENTATION_MAP" || rm->args.size() < 2 ||
                rm->args[0].kind != StepVal::Kind::Ref || rm->args[1].kind != StepVal::Kind::Ref) {
                return fail("Invalid STEP REPRESENTATION_MAP");
            }
            const auto* origEnt = ev.get(rm->args[0].refId);
            const auto* childRep = ev.get(rm->args[1].refId);
            Mat4d testTarg{};
            if (!origEnt || origEnt->type != "AXIS2_PLACEMENT_3D" ||
                !childRep || !isGeometricShapeRep(*childRep) ||
                !evalTargetTransformMat4d(ev, (*miArgs)[off + 1].refId, testTarg)) {
                return fail("Unsupported STEP mapped assembly placement");
            }
        }
    }

    auto appendTriangulatedFace = [&](const StepEntity& e, CanonicalMesh& dst) -> bool {
        if (e.args.size() < 6) return false;
        const auto* coords = ev.getRef(e.args[1]);
        if (!coords || coords->type != "COORDINATES_LIST" || coords->args.size() < 3 || coords->args[2].kind != StepVal::Kind::List)
            return false;
        const size_t count = coords->args[2].list.size();
        if (coords->args[1].kind != StepVal::Kind::Number || coords->args[1].num != static_cast<f64>(count) || count > kInvalidU32 - dst.positions.size())
            return false;
        const u32 base = static_cast<u32>(dst.positions.size());
        for (const auto& ptVal : coords->args[2].list) {
            Vec3d p{};
            if (!ev.readVec3(ptVal, p, true)) return false;
            dst.positions.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)});
        }
        if (e.args[5].kind != StepVal::Kind::List) return false;
        for (const auto& triVal : e.args[5].list) {
            if (triVal.kind != StepVal::Kind::List || triVal.list.size() != 3) return false;
            for (const auto& v : triVal.list) {
                if (v.kind != StepVal::Kind::Number || v.num < 1 || v.num > static_cast<f64>(count) || v.num != std::floor(v.num)) return false;
                dst.indices.push_back(base + static_cast<u32>(v.num) - 1u);
            }
        }
        return true;
    };

    // Map PRODUCT_DEFINITION -> SHAPE_REPRESENTATION and PRODUCT name for assembly metadata
    std::unordered_map<u32, u32> pdToRep;
    std::unordered_map<u32, std::string> repProductName;
    for (u32 id : entityOrder) {
        const auto& e = ents.at(id);
        if (e.type != "SHAPE_DEFINITION_REPRESENTATION" || e.args.size() < 2 ||
            e.args[0].kind != StepVal::Kind::Ref || e.args[1].kind != StepVal::Kind::Ref) continue;
        const u32 repId = e.args[1].refId;
        const auto* pds = ev.get(e.args[0].refId);
        if (!pds || pds->type != "PRODUCT_DEFINITION_SHAPE" || pds->args.size() < 3 || pds->args[2].kind != StepVal::Kind::Ref) continue;
        const u32 pdId = pds->args[2].refId;
        pdToRep[pdId] = repId;
        if (const auto* pd = ev.get(pdId); pd && pd->args.size() >= 3 && pd->args[2].kind == StepVal::Kind::Ref) {
            if (const auto* pdf = ev.get(pd->args[2].refId); pdf && pdf->args.size() >= 3 && pdf->args[2].kind == StepVal::Kind::Ref) {
                if (const auto* prod = ev.get(pdf->args[2].refId); prod && prod->type == "PRODUCT" && prod->args.size() >= 2) {
                    const std::string& pn = !prod->args[1].str.empty() ? prod->args[1].str : prod->args[0].str;
                    if (!pn.empty() && pn != "NONE") repProductName[repId] = pn;
                }
            }
        }
    }

    // Map representation-relationship ID -> NAUO (parentRepId, childRepId, instanceName)
    struct NauoLink { u32 parentRep = 0; u32 childRep = 0; std::string name; };
    std::unordered_map<u32, NauoLink> relToNauo;
    for (u32 id : entityOrder) {
        const auto& e = ents.at(id);
        if (e.type != "CONTEXT_DEPENDENT_SHAPE_REPRESENTATION" || e.args.size() < 2 ||
            e.args[0].kind != StepVal::Kind::Ref || e.args[1].kind != StepVal::Kind::Ref) continue;
        const u32 relId = e.args[0].refId;
        const auto* pds = ev.get(e.args[1].refId);
        if (!pds || pds->args.size() < 3 || pds->args[2].kind != StepVal::Kind::Ref) continue;
        const auto* nauo = ev.get(pds->args[2].refId);
        if (!nauo || nauo->type != "NEXT_ASSEMBLY_USAGE_OCCURRENCE" || nauo->args.size() < 5 ||
            nauo->args[3].kind != StepVal::Kind::Ref || nauo->args[4].kind != StepVal::Kind::Ref) continue;
        const auto itP = pdToRep.find(nauo->args[3].refId);
        const auto itC = pdToRep.find(nauo->args[4].refId);
        if (itP != pdToRep.end() && itC != pdToRep.end()) {
            std::string nm = !nauo->args[1].str.empty() ? nauo->args[1].str : nauo->args[0].str;
            relToNauo[relId] = NauoLink{itP->second, itC->second, std::move(nm)};
        }
    }

    struct RepChildLink {
        u32         childRepId = 0;
        Mat4d       stepMat    = Mat4d::identity();
        std::string name;
    };
    std::unordered_map<u32, std::vector<RepChildLink>> repChildren;
    std::unordered_map<u32, u32>                       repInDegree;
    std::unordered_map<u32, bool>                      repHasDirectGeom;

    auto itemIsDirectGeom = [&](const StepEntity& item) -> bool {
        return item.type == "MANIFOLD_SOLID_BREP" ||
               item.type == "BREP_WITH_VOIDS" ||
               item.type == "FACETED_BREP" ||
               item.type == "SHELL_BASED_SURFACE_MODEL" ||
               item.type == "CLOSED_SHELL" ||
               item.type == "OPEN_SHELL" ||
               item.type == "TESSELLATED_SOLID" ||
               item.type == "TESSELLATED_SHELL" ||
               item.type == "TRIANGULATED_FACE" ||
               item.type == "ADVANCED_FACE";
    };

    for (u32 id : entityOrder) {
        const auto& e = ents.at(id);
        if (!isGeometricShapeRep(e)) continue;
        bool hasGeom = false;
        if (const auto* items = repItemsList(e)) {
            for (const auto& iv : *items) {
                if (iv.kind != StepVal::Kind::Ref) continue;
                const auto* item = ev.get(iv.refId);
                if (!item) continue;
                if (itemIsDirectGeom(*item)) hasGeom = true;
                if (item->type == "MAPPED_ITEM" || item->hasPart("MAPPED_ITEM")) {
                    const auto* miArgs = item->findPart("MAPPED_ITEM");
                    const size_t off = (item->type == "COMPOUND") ? 0u : 1u;
                    const auto* rm = ev.get((*miArgs)[off].refId);
                    const u32 origId = rm->args[0].refId;
                    const u32 childRepId = rm->args[1].refId;
                    Mat4d targMat = Mat4d::identity();
                    evalTargetTransformMat4d(ev, (*miArgs)[off + 1].refId, targMat);
                    const Mat4d origMat = placementToMat4d(ev.evalPlacement(origId));
                    const Mat4d stepMat = Mat4d::mulAffine(targMat, Mat4d::inverseAffine(origMat));
                    std::string instName;
                    if (item->type != "COMPOUND" && !item->args.empty() && !item->args[0].str.empty() && item->args[0].str != "NONE") {
                        instName = item->args[0].str;
                    }
                    repChildren[id].push_back({childRepId, stepMat, std::move(instName)});
                    ++repInDegree[childRepId];
                }
            }
        }
        repHasDirectGeom[id] = hasGeom;
    }

    bool hasNonTrivialAssemblyRel = false;
    std::vector<std::pair<u32, u32>> plainShapeRelPairs;
    for (u32 id : entityOrder) {
        const auto& e = ents.at(id);
        const bool hasRr   = e.hasPart("REPRESENTATION_RELATIONSHIP") || e.type == "SHAPE_REPRESENTATION_RELATIONSHIP";
        const bool hasRrwt = e.hasPart("REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION");
        if (!hasRr) continue;

        u32 rep1Id = 0, rep2Id = 0;
        if (const auto* rr = e.findPart("REPRESENTATION_RELATIONSHIP"); rr && rr->size() >= 4) {
            if ((*rr)[2].kind == StepVal::Kind::Ref) rep1Id = (*rr)[2].refId;
            if ((*rr)[3].kind == StepVal::Kind::Ref) rep2Id = (*rr)[3].refId;
        } else if (e.args.size() >= 4) {
            if (e.args[2].kind == StepVal::Kind::Ref) rep1Id = e.args[2].refId;
            if (e.args[3].kind == StepVal::Kind::Ref) rep2Id = e.args[3].refId;
        }
        const auto* rep1 = ev.get(rep1Id);
        const auto* rep2 = ev.get(rep2Id);
        if (!rep1 || !rep2 || !isGeometricShapeRep(*rep1) || !isGeometricShapeRep(*rep2) || rep1Id == rep2Id) continue;

        if (!hasRrwt) {
            plainShapeRelPairs.emplace_back(rep1Id, rep2Id);
            continue;
        }

        u32 transOpId = 0;
        if (const auto* rrwt = e.findPart("REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION")) {
            if (e.type == "COMPOUND" && !rrwt->empty() && (*rrwt)[0].kind == StepVal::Kind::Ref) transOpId = (*rrwt)[0].refId;
            else if (rrwt->size() >= 5 && (*rrwt)[4].kind == StepVal::Kind::Ref) transOpId = (*rrwt)[4].refId;
        }
        const auto* transOp = ev.get(transOpId);
        if (!transOp || transOp->type != "ITEM_DEFINED_TRANSFORMATION" || transOp->args.size() < 4 ||
            transOp->args[2].kind != StepVal::Kind::Ref || transOp->args[3].kind != StepVal::Kind::Ref) {
            continue;
        }
        const u32 item1Id = transOp->args[2].refId;
        const u32 item2Id = transOp->args[3].refId;

        auto repContainsItem = [&](const StepEntity& rep, u32 itemId) -> bool {
            const auto* items = repItemsList(rep);
            if (!items) return false;
            for (const auto& iv : *items) if (iv.kind == StepVal::Kind::Ref && iv.refId == itemId) return true;
            return false;
        };

        u32 parentRepId = rep2Id;
        u32 childRepId  = rep1Id;
        u32 origItemId  = item1Id;
        u32 targItemId  = item2Id;
        std::string instName;

        if (auto itN = relToNauo.find(id); itN != relToNauo.end()) {
            parentRepId = itN->second.parentRep;
            childRepId  = itN->second.childRep;
            instName    = itN->second.name;
            const auto* pRep = ev.get(parentRepId);
            const auto* cRep = ev.get(childRepId);
            if (pRep && cRep && repContainsItem(*pRep, item1Id) && !repContainsItem(*pRep, item2Id) && repContainsItem(*cRep, item2Id)) {
                origItemId = item2Id;
                targItemId = item1Id;
            }
        } else if (repContainsItem(*rep1, item2Id) && !repContainsItem(*rep2, item2Id)) {
            parentRepId = rep1Id;
            childRepId  = rep2Id;
        }

        Mat4d targMat = Mat4d::identity();
        if (!evalTargetTransformMat4d(ev, targItemId, targMat)) continue;
        const Mat4d origMat = placementToMat4d(ev.evalPlacement(origItemId));
        const Mat4d stepMat = Mat4d::mulAffine(targMat, Mat4d::inverseAffine(origMat));
        repChildren[parentRepId].push_back({childRepId, stepMat, std::move(instName)});
        ++repInDegree[childRepId];
        if (!isIdentityMat4d(stepMat) || repInDegree[childRepId] > 1u) {
            hasNonTrivialAssemblyRel = true;
        }
    }

    const bool useAssemblyGraph = anyMappedItemEntity || hasNonTrivialAssemblyRel;
    if (useAssemblyGraph) {
        // Bridge wrapper SHAPE_REPRESENTATION <-> subtype ADVANCED_BREP_SHAPE_REPRESENTATION pairs
        for (const auto& [r1, r2] : plainShapeRelPairs) {
            if (!repHasDirectGeom[r1] && repHasDirectGeom[r2]) {
                repChildren[r1].push_back({r2, Mat4d::identity(), {}});
                ++repInDegree[r2];
            } else if (repHasDirectGeom[r1] && !repHasDirectGeom[r2]) {
                repChildren[r2].push_back({r1, Mat4d::identity(), {}});
                ++repInDegree[r1];
            }
        }

        // Detect cycles in assembly representation graph
        std::unordered_map<u32, u8> visitState; // 0=unvisited, 1=visiting, 2=done
        auto hasCycleDfs = [&](const auto& self, u32 repId) -> bool {
            const u8 st = visitState[repId];
            if (st == 1u) return true;
            if (st == 2u) return false;
            visitState[repId] = 1u;
            if (auto it = repChildren.find(repId); it != repChildren.end()) {
                for (const auto& edge : it->second) {
                    if (self(self, edge.childRepId)) return true;
                }
            }
            visitState[repId] = 2u;
            return false;
        };
        for (u32 id : entityOrder) {
            if (isGeometricShapeRep(ents.at(id)) && hasCycleDfs(hasCycleDfs, id)) {
                return fail("Cyclic STEP assembly representation");
            }
        }

        // Build cached prototype meshes per representation (each finalized once into Frame Y-up)
        struct ProtoMesh {
            std::string   name;
            CanonicalMesh mesh;
        };
        std::vector<ProtoMesh> prototypes;
        std::unordered_map<u32, std::vector<u32>> repProtos;

        auto buildRepPrototypes = [&](u32 repId) -> bool {
            if (repProtos.contains(repId)) return true;
            std::vector<u32> pIndices;
            const auto* repEnt = ev.get(repId);
            const auto* items  = repEnt ? repItemsList(*repEnt) : nullptr;
            if (!items) { repProtos.emplace(repId, std::move(pIndices)); return true; }

            std::string fallbackRepName;
            if (auto itPn = repProductName.find(repId); itPn != repProductName.end()) fallbackRepName = itPn->second;
            else if (repEnt) fallbackRepName = repNameString(*repEnt);
            if (fallbackRepName.empty() || fallbackRepName == "NONE") fallbackRepName = name.empty() ? "STEP_Part" : name;

            std::unordered_set<u32> localShells;
            std::unordered_set<u32> localFaces;
            auto tessShellLocal = [&](u32 shellId, CanonicalMesh& dst) {
                const auto* sh = ev.get(shellId);
                if (!sh || sh->args.size() < 2 || sh->args[1].kind != StepVal::Kind::List) return;
                localShells.insert(shellId);
                for (const auto& fRef : sh->args[1].list) {
                    if (fRef.kind != StepVal::Kind::Ref) continue;
                    const auto* f = ev.get(fRef.refId);
                    if (f && f->type == "ADVANCED_FACE") {
                        localFaces.insert(fRef.refId);
                        tessellateAdvancedFace(ev, *f, dst);
                    }
                }
            };

            CanonicalMesh looseTess{};
            CanonicalMesh looseFaces{};
            for (const auto& iv : *items) {
                if (iv.kind != StepVal::Kind::Ref) continue;
                const auto* item = ev.get(iv.refId);
                if (!item) continue;
                if ((item->type == "MANIFOLD_SOLID_BREP" || item->type == "BREP_WITH_VOIDS" || item->type == "FACETED_BREP") && item->args.size() >= 2) {
                    CanonicalMesh cm{};
                    if (item->args[1].kind == StepVal::Kind::Ref) tessShellLocal(item->args[1].refId, cm);
                    if (item->type == "BREP_WITH_VOIDS" && item->args.size() >= 3 && item->args[2].kind == StepVal::Kind::List) {
                        for (const auto& vRef : item->args[2].list) {
                            if (vRef.kind == StepVal::Kind::Ref) {
                                const auto* ocs = ev.get(vRef.refId);
                                if (ocs && ocs->type == "ORIENTED_CLOSED_SHELL" && ocs->args.size() >= 3 && ocs->args[2].kind == StepVal::Kind::Ref) {
                                    tessShellLocal(ocs->args[2].refId, cm);
                                } else {
                                    tessShellLocal(vRef.refId, cm);
                                }
                            }
                        }
                    }
                    if (!weldAndFinalizeMesh(cm)) return false;
                    if (!cm.indices.empty()) {
                        std::string pName = (!item->args[0].str.empty() && item->args[0].str != "NONE") ? item->args[0].str : fallbackRepName;
                        pIndices.push_back(static_cast<u32>(prototypes.size()));
                        prototypes.push_back({std::move(pName), std::move(cm)});
                    }
                } else if (item->type == "SHELL_BASED_SURFACE_MODEL" && item->args.size() >= 2 && item->args[1].kind == StepVal::Kind::List) {
                    CanonicalMesh cm{};
                    for (const auto& sRef : item->args[1].list) {
                        if (sRef.kind == StepVal::Kind::Ref) tessShellLocal(sRef.refId, cm);
                    }
                    if (!weldAndFinalizeMesh(cm)) return false;
                    if (!cm.indices.empty()) {
                        std::string pName = (!item->args[0].str.empty() && item->args[0].str != "NONE") ? item->args[0].str : fallbackRepName;
                        pIndices.push_back(static_cast<u32>(prototypes.size()));
                        prototypes.push_back({std::move(pName), std::move(cm)});
                    }
                } else if ((item->type == "CLOSED_SHELL" || item->type == "OPEN_SHELL") && !localShells.contains(item->id)) {
                    CanonicalMesh cm{};
                    tessShellLocal(item->id, cm);
                    if (!weldAndFinalizeMesh(cm)) return false;
                    if (!cm.indices.empty()) {
                        std::string pName = (!item->args.empty() && !item->args[0].str.empty() && item->args[0].str != "NONE") ? item->args[0].str : fallbackRepName;
                        pIndices.push_back(static_cast<u32>(prototypes.size()));
                        prototypes.push_back({std::move(pName), std::move(cm)});
                    }
                } else if (item->type == "TRIANGULATED_FACE") {
                    if (!appendTriangulatedFace(*item, looseTess)) return false;
                } else if ((item->type == "TESSELLATED_SOLID" || item->type == "TESSELLATED_SHELL") && item->args.size() >= 2) {
                    for (const auto& arg : item->args) {
                        if (arg.kind != StepVal::Kind::List) continue;
                        for (const auto& tfRef : arg.list) {
                            const auto* tf = ev.getRef(tfRef);
                            if (tf && tf->type == "TRIANGULATED_FACE" && !appendTriangulatedFace(*tf, looseTess)) return false;
                        }
                    }
                } else if (item->type == "ADVANCED_FACE" && !localFaces.contains(item->id)) {
                    tessellateAdvancedFace(ev, *item, looseFaces);
                }
            }

            if (!weldAndFinalizeMesh(looseTess)) return false;
            if (!looseTess.indices.empty()) {
                pIndices.push_back(static_cast<u32>(prototypes.size()));
                prototypes.push_back({fallbackRepName, std::move(looseTess)});
            }
            if (!weldAndFinalizeMesh(looseFaces)) return false;
            if (!looseFaces.indices.empty()) {
                pIndices.push_back(static_cast<u32>(prototypes.size()));
                prototypes.push_back({fallbackRepName, std::move(looseFaces)});
            }

            repProtos.emplace(repId, std::move(pIndices));
            return true;
        };

        for (u32 id : entityOrder) {
            if (isGeometricShapeRep(ents.at(id))) {
                if (!buildRepPrototypes(id)) return fail("Invalid STEP mesh indices or coordinates");
            }
        }

        struct AssemblyInstance {
            u32         protoIdx   = 0;
            std::string name;
            Mat4d       frameLocal = Mat4d::identity();
        };
        std::vector<AssemblyInstance> instances;

        auto instantiateRep = [&](const auto& self, u32 repId, const Mat4d& stepWorld, const std::string& overrideName, u32 depth) -> bool {
            if (depth > 32u) return false;
            if (auto itP = repProtos.find(repId); itP != repProtos.end()) {
                const Mat4d frameMat = stepTransformToFrameYUp(stepWorld);
                for (u32 pIdx : itP->second) {
                    std::string instName = (!overrideName.empty() && itP->second.size() == 1u)
                                               ? overrideName
                                               : prototypes[pIdx].name;
                    instances.push_back({pIdx, std::move(instName), frameMat});
                }
            }
            if (auto itC = repChildren.find(repId); itC != repChildren.end()) {
                for (const auto& edge : itC->second) {
                    std::string childName = edge.name;
                    if (childName.empty()) {
                        if (auto itPn = repProductName.find(edge.childRepId); itPn != repProductName.end()) {
                            childName = itPn->second;
                        }
                    }
                    if (!self(self, edge.childRepId, Mat4d::mulAffine(stepWorld, edge.stepMat), childName, depth + 1u)) {
                        return false;
                    }
                }
            }
            return true;
        };

        for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
            if (!isGeometricShapeRep(e)) continue;
            if (repInDegree[id] > 0u) continue;
            const bool hasProtos = !repProtos[id].empty();
            const bool hasKids   = repChildren.contains(id) && !repChildren[id].empty();
            if (!hasProtos && !hasKids) continue;
            if (!instantiateRep(instantiateRep, id, Mat4d::identity(), {}, 0u)) {
                return fail("STEP assembly hierarchy exceeds maximum nesting depth");
            }
        }

        if (instances.empty()) {
            return fail("STEP assembly contained no supported B-Rep solids/surfaces");
        }

        if (!merge) {
            scene.clear();
            meshes.clear();
        }

        // Upload only referenced unique prototype meshes (shared across MAPPED_ITEM occurrences!)
        std::vector<u32> protoToMeshSlot(prototypes.size(), kInvalidU32);
        for (const auto& inst : instances) {
            if (protoToMeshSlot[inst.protoIdx] != kInvalidU32) continue;
            auto& proto = prototypes[inst.protoIdx];
            proto.mesh.name = proto.name;
            if (meshes.size() >= kInvalidU32 - meshBase) return fail("Too many imported STEP meshes");
            const u32 mIdx = static_cast<u32>(meshBase + meshes.size());
            meshes.push_back(std::move(proto.mesh));
            protoToMeshSlot[inst.protoIdx] = mIdx;
            ++outResult.importedMeshes;
        }

        HistoryEntry mergeHist{};
        mergeHist.label = "Import STEP";
        EntityId parentGroup = EntityId::invalid();
        if (instances.size() > 1u) {
            EntityCreateDesc gd{};
            gd.guid = nextImportGuid();
            gd.name = name.empty() ? "STEP_Assembly" : name;
            gd.kind = EntityKind::Group;
            parentGroup = scene.createEntity(gd);
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(parentGroup)});
            outResult.rootEntities.push_back(parentGroup);
            ++outResult.importedEntities;
        }

        Aabb3f totalBounds{};
        for (const auto& inst : instances) {
            const u32 mIdx = protoToMeshSlot[inst.protoIdx];
            const CanonicalMesh& cm = meshes[mIdx - meshBase];
            expandBoundsTransformed(totalBounds, cm.bounds, inst.frameLocal);

            EntityCreateDesc md{};
            md.guid        = nextImportGuid();
            md.name        = inst.name;
            md.kind        = EntityKind::Mesh;
            md.parent      = parentGroup;
            md.local       = inst.frameLocal;
            md.meshIndex   = mIdx;
            md.localSphere = cm.sphere;
            const EntityId eid = scene.createEntity(md);
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
            if (!parentGroup.isValid()) outResult.rootEntities.push_back(eid);
            ++outResult.importedEntities;
        }

        if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
        scene.evaluateHierarchy(jobs);
        outResult.worldBounds = totalBounds;
        return true;
    }

    // Collect named solids/shells
    struct StepPart {
        std::string   name;
        CanonicalMesh mesh;
    };
    std::vector<StepPart> parts;
    std::unordered_set<u32> consumedShells;
    std::unordered_set<u32> consumedFaces;

    auto tessellateShell = [&](u32 shellId, CanonicalMesh& dst) {
        const auto* sh = ev.get(shellId);
        if (!sh || sh->args.size() < 2 || sh->args[1].kind != StepVal::Kind::List) return;
        consumedShells.insert(shellId);
        for (const auto& fRef : sh->args[1].list) {
            if (fRef.kind != StepVal::Kind::Ref) continue;
            const auto* f = ev.get(fRef.refId);
            if (f && f->type == "ADVANCED_FACE") {
                consumedFaces.insert(fRef.refId);
                tessellateAdvancedFace(ev, *f, dst);
            }
        }
    };

    // 1. MANIFOLD_SOLID_BREP -> named solids
    for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
        if (e.type != "MANIFOLD_SOLID_BREP" || e.args.size() < 2) continue;
        CanonicalMesh cm{};
        if (e.args[1].kind == StepVal::Kind::Ref) tessellateShell(e.args[1].refId, cm);
        if (!weldAndFinalizeMesh(cm)) return fail("Invalid STEP mesh indices or coordinates");
        if (!cm.indices.empty()) {
            std::string pName = (!e.args[0].str.empty() && e.args[0].str != "NONE") ? e.args[0].str : (name.empty() ? "STEP_Solid" : name);
            parts.push_back({std::move(pName), std::move(cm)});
        }
    }

    // 2. Remaining CLOSED_SHELL / OPEN_SHELL not inside a MANIFOLD_SOLID_BREP
    for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
        if ((e.type != "CLOSED_SHELL" && e.type != "OPEN_SHELL") || consumedShells.contains(id)) continue;
        CanonicalMesh cm{};
        tessellateShell(id, cm);
        if (!weldAndFinalizeMesh(cm)) return fail("Invalid STEP mesh indices or coordinates");
        if (!cm.indices.empty()) {
            std::string pName = (!e.args.empty() && !e.args[0].str.empty()) ? e.args[0].str : (name.empty() ? "STEP_Shell" : name);
            parts.push_back({std::move(pName), std::move(cm)});
        }
    }

    // 3. AP242 TRIANGULATED_FACE (pre-tessellated STEP!)
    {
        CanonicalMesh tessCm{};
        for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
            if (e.type != "TRIANGULATED_FACE") continue;
            if (e.args.size() < 6) return fail("Truncated STEP triangulated face");
            const auto* coords = ev.getRef(e.args[1]);
            if (!coords || coords->type != "COORDINATES_LIST" || coords->args.size() < 3 || coords->args[2].kind != StepVal::Kind::List)
                return fail("Invalid STEP coordinates list");
            const size_t count = coords->args[2].list.size();
            if (coords->args[1].kind != StepVal::Kind::Number || coords->args[1].num != static_cast<f64>(count) || count > kInvalidU32-tessCm.positions.size()) return fail("Invalid STEP coordinate count");
            const u32 base = static_cast<u32>(tessCm.positions.size());
            for (const auto& ptVal : coords->args[2].list) {
                Vec3d p{};
                if (!ev.readVec3(ptVal, p, true)) return fail("Invalid STEP coordinate");
                tessCm.positions.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)});
            }
            if (e.args[5].kind != StepVal::Kind::List) return fail("Invalid STEP triangle list");
            for (const auto& triVal : e.args[5].list) {
                if (triVal.kind != StepVal::Kind::List || triVal.list.size() != 3) return fail("Invalid STEP triangle");
                for (const auto& v : triVal.list) {
                    if (v.kind != StepVal::Kind::Number || v.num < 1 || v.num > static_cast<f64>(count) || v.num != std::floor(v.num)) return fail("STEP triangle index out of range");
                    tessCm.indices.push_back(base + static_cast<u32>(v.num) - 1u);
                }
            }
        }
        if (!weldAndFinalizeMesh(tessCm)) return fail("Invalid STEP tessellated mesh");
        if (!tessCm.indices.empty()) {
            parts.push_back({name.empty() ? "STEP_Tessellated" : name, std::move(tessCm)});
        }
    }

    // 4. Loose ADVANCED_FACE entities not belonging to any shell
    {
        CanonicalMesh looseCm{};
        for (u32 id : entityOrder) {
            const auto& e = ents.at(id);
            if (e.type == "ADVANCED_FACE" && !consumedFaces.contains(id)) {
                tessellateAdvancedFace(ev, e, looseCm);
            }
        }
        if (!weldAndFinalizeMesh(looseCm)) return fail("Invalid STEP surface mesh");
        if (!looseCm.indices.empty()) {
            parts.push_back({name.empty() ? "STEP_Surface" : name, std::move(looseCm)});
        }
    }

    if (parts.empty()) {
        if (outError) *outError = "STEP file contained no supported B-Rep solids/surfaces";
        return false;
    }

    if (!merge) {
        scene.clear();
        meshes.clear();
    }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import STEP";
    EntityId parentGroup = EntityId::invalid();
    if (parts.size() > 1) {
        EntityCreateDesc gd{};
        gd.guid = nextImportGuid();
        gd.name = name.empty() ? "STEP_Assembly" : name;
        gd.kind = EntityKind::Group;
        parentGroup = scene.createEntity(gd);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(parentGroup)});
        outResult.rootEntities.push_back(parentGroup);
        ++outResult.importedEntities;
    }

    Aabb3f totalBounds{};
    for (auto& part : parts) {
        part.mesh.name = part.name;
        if (meshes.size() >= kInvalidU32 - meshBase) return fail("Too many imported STEP meshes");
        const u32 mIdx = static_cast<u32>(meshBase + meshes.size());
        const BoundingSphere4f sp = part.mesh.sphere;
        totalBounds.expand(part.mesh.bounds.min);
        totalBounds.expand(part.mesh.bounds.max);
        meshes.push_back(std::move(part.mesh));

        EntityCreateDesc md{};
        md.guid = nextImportGuid();
        md.name        = part.name;
        md.kind        = EntityKind::Mesh;
        md.parent      = parentGroup;
        md.meshIndex   = mIdx;
        md.localSphere = sp;
        const EntityId eid = scene.createEntity(md);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        if (!parentGroup.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
        ++outResult.importedMeshes;
    }

    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    scene.evaluateHierarchy(jobs);
    outResult.worldBounds = totalBounds;
    return true;
}

bool importStepBytes(std::span<const u8> bytes,
                     const std::string& name,
                     SceneStore& scene,
                     std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs,
                     MeshImportResult& outResult,
                     bool merge,
                     std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        // Stage authoring only; old canonical polygon buffers remain in place
        // until all source geometry, metrics and new entities are validated.
        SceneStore staged = scene;
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult{};
        const size_t meshBase = merge ? meshes.size() : 0;
        if (meshBase >= kInvalidU32) {
            if (outError) *outError = "Too many STEP destination meshes";
            return false;
        }
        if (!importStepBytesImpl(bytes, name, staged, importedMeshes, jobs, importedResult,
                                merge, outError, meshBase)) return false;
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) {
                if (outError) *outError = "STEP mesh array exceeds addressable storage";
                return false;
            }
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else meshes = std::move(importedMeshes);
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (outError) *outError = "STEP allocation failed";
    } catch (const std::length_error&) {
        if (outError) *outError = "STEP size exceeds addressable storage";
    }
    return false;
#endif
}

bool importStepFile(const std::filesystem::path& path,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)jobs; (void)outResult; (void)merge;
    if (outError) *outError = "Filesystem STEP I/O unavailable in WASM";
    return false;
#else
#if defined(__cpp_exceptions)
    try {
#endif
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open STEP file: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz <= 0) {
        if (outError) *outError = "Empty STEP file: " + pathToUtf8(path);
        return false;
    }
    const u64 byteCount = static_cast<u64>(static_cast<std::streamoff>(sz));
    std::vector<u8> bytes;
    if (byteCount > std::numeric_limits<size_t>::max() ||
        byteCount > static_cast<u64>(std::numeric_limits<std::streamsize>::max()) ||
        byteCount > bytes.max_size()) {
        if (outError) *outError = "STEP file size exceeds addressable storage";
        return false;
    }
    bytes.resize(static_cast<size_t>(byteCount));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        if (outError) *outError = "Truncated STEP file read";
        return false;
    }
    return importStepBytes(bytes, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (outError) *outError = "STEP file allocation failed";
    } catch (const std::length_error&) {
        if (outError) *outError = "STEP file size exceeds addressable storage";
    }
    return false;
#endif
#endif
}

bool exportSceneToStepBytes(const SceneStore& scene,
                            std::span<const CanonicalMesh> meshes,
                            std::vector<u8>& outBytes,
                            f64 sceneToMmScale) {
    outBytes.clear();
    if (!std::isfinite(sceneToMmScale) || sceneToMmScale <= 0.0) return false;
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;

    std::ostringstream data;
    data << std::setprecision(15);
    u32 nextId = 1;
    auto allocId = [&]() -> u32 { return nextId++; };
    bool hadNonFinite = false;
    auto fin3 = [](Vec3d v) -> bool { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    auto safeUnit = [&](Vec3d v) -> Vec3d {
        if (!fin3(v)) { hadNonFinite = true; return {0.0, 0.0, 1.0}; }
        const f64 m = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
        if (!(m > 1e-300)) return {0.0, 0.0, 1.0};
        const Vec3d s = v * (1.0 / m);
        const f64 l = std::hypot(s.x, s.y, s.z);
        return (std::isfinite(l) && l > 1e-12) ? (s * (1.0 / l)) : Vec3d{0.0, 0.0, 1.0};
    };

    // Unit context: SI MILLI METRE + RADIAN + STERADIAN
    const u32 idLenUnit  = allocId();
    const u32 idAngUnit  = allocId();
    const u32 idSolUnit  = allocId();
    const u32 idUnitCtx  = allocId();
    data << "#" << idLenUnit << "=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n";
    data << "#" << idAngUnit << "=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));\n";
    data << "#" << idSolUnit << "=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());\n";
    data << "#" << idUnitCtx << "=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#"
         << idLenUnit << ",#" << idAngUnit << ",#" << idSolUnit << "))REPRESENTATION_CONTEXT('Frame','3D'));\n";

    std::vector<u32> brepIds;
    u32 totalFaces = 0;

    // Frame Y-up (x, y, z) -> STEP Z-up (x, -z, y), exact inverse of import (x, z, -y), det=+1 (BUG-P027).
    auto toStep = [](Vec3d p) -> Vec3d { return {p.x, -p.z, p.y}; };
    auto emitPoint = [&](Vec3d p) -> u32 {
        const Vec3d sp = toStep(p);
        if (!fin3(sp)) { hadNonFinite = true; return 0u; }
        const u32 id = allocId();
        data << "#" << id << "=CARTESIAN_POINT('',(" << sp.x << "," << sp.y << "," << sp.z << "));\n";
        return id;
    };
    auto emitDir = [&](Vec3d d) -> u32 {
        const Vec3d sd = toStep(d);
        if (!fin3(sd)) { hadNonFinite = true; return 0u; }
        const Vec3d u = safeUnit(sd);
        if (!fin3(u)) { hadNonFinite = true; return 0u; }
        const u32 id = allocId();
        data << "#" << id << "=DIRECTION('',(" << u.x << "," << u.y << "," << u.z << "));\n";
        return id;
    };
    auto emitAxis2 = [&](Vec3d orig, Vec3d zAxis, Vec3d xAxis) -> u32 {
        const u32 idO = emitPoint(orig);
        const u32 idZ = emitDir(zAxis);
        const u32 idX = emitDir(xAxis);
        const u32 idA = allocId();
        data << "#" << idA << "=AXIS2_PLACEMENT_3D('',#" << idO << ",#" << idZ << ",#" << idX << ");\n";
        return idA;
    };
    struct CachedEdge { u32 ecId; u32 startIdx; };
    auto emitLinearEdgeLoop = [&](const std::vector<Vec3d>& pts,
                                  const std::vector<u32>& cpIds,
                                  const std::vector<u32>& vpIds,
                                  std::unordered_map<u64, CachedEdge>& edgeCache,
                                  std::span<const u32> ring) -> u32 {
        std::vector<u32> oeIds;
        oeIds.reserve(ring.size());
        for (size_t k = 0; k < ring.size(); ++k) {
            const u32 a = ring[k];
            const u32 b = ring[(k + 1) % ring.size()];
            const u64 eKey = (static_cast<u64>(std::min(a, b)) << 32) | static_cast<u64>(std::max(a, b));
            u32 ecId = 0;
            bool sameSense = true;
            auto it = edgeCache.find(eKey);
            if (it != edgeCache.end()) {
                ecId = it->second.ecId;
                sameSense = (it->second.startIdx == a);
            } else {
                const Vec3d diff = pts[b] - pts[a];
                const f64 segLen = std::max(std::hypot(diff.x, diff.y, diff.z), 1e-9);
                if (!fin3(diff) || !std::isfinite(segLen)) { hadNonFinite = true; return 0u; }
                const u32 idDir  = emitDir(diff);
                const u32 idVec  = allocId();
                const u32 idLine = allocId();
                ecId             = allocId();
                data << "#" << idVec  << "=VECTOR('',#" << idDir << "," << segLen << ");\n";
                data << "#" << idLine << "=LINE('',#" << cpIds[a] << ",#" << idVec << ");\n";
                data << "#" << ecId   << "=EDGE_CURVE('',#" << vpIds[a] << ",#" << vpIds[b] << ",#" << idLine << ",.T.);\n";
                edgeCache.emplace(eKey, CachedEdge{ecId, a});
                sameSense = true;
            }
            const u32 idOe = allocId();
            data << "#" << idOe << "=ORIENTED_EDGE('',*,*,#" << ecId << "," << (sameSense ? ".T." : ".F.") << ");\n";
            oeIds.push_back(idOe);
        }
        const u32 idLoop = allocId();
        data << "#" << idLoop << "=EDGE_LOOP('',(";
        for (size_t k = 0; k < oeIds.size(); ++k) {
            if (k > 0) data << ",";
            data << "#" << oeIds[k];
        }
        data << "));\n";
        return idLoop;
    };
    auto emitCircleEdgeLoop = [&](Vec3d center, Vec3d axisZ, Vec3d axisX, f64 radius, bool sense) -> u32 {
        const Vec3d p0 = center + safeUnit(axisX) * radius;
        if (!std::isfinite(radius) || !fin3(p0)) { hadNonFinite = true; return 0u; }
        const u32 idPt = emitPoint(p0);
        const u32 idVp = allocId();
        data << "#" << idVp << "=VERTEX_POINT('',#" << idPt << ");\n";
        const u32 idAx = emitAxis2(center, axisZ, axisX);
        const u32 idCi = allocId();
        data << "#" << idCi << "=CIRCLE('',#" << idAx << "," << radius << ");\n";
        const u32 idEc = allocId();
        data << "#" << idEc << "=EDGE_CURVE('',#" << idVp << ",#" << idVp << ",#" << idCi << ",.T.);\n";
        const u32 idOe = allocId();
        data << "#" << idOe << "=ORIENTED_EDGE('',*,*,#" << idEc << "," << (sense ? ".T." : ".F.") << ");\n";
        const u32 idEl = allocId();
        data << "#" << idEl << "=EDGE_LOOP('',(#" << idOe << "));\n";
        return idEl;
    };

    for (const auto& occ : occs) {
        const EntityId owner = occ.ownerId;
        const bool alive = owner.isValid() && scene.isAlive(owner);
        const EntityKind kind = alive ? scene.kinds()[scene.toDense(owner)] : EntityKind::Mesh;
        std::string partName = (alive && !scene.names()[scene.toDense(owner)].empty())
                                   ? scene.names()[scene.toDense(owner)]
                                   : ("Part_" + std::to_string(brepIds.size() + 1));
        for (char& c : partName) if (c == '\'' || c == '\n' || c == '\r') c = '_';

        const Vec3d xCol = occ.world.transformVector({1.0, 0.0, 0.0});
        const Vec3d yCol = occ.world.transformVector({0.0, 1.0, 0.0});
        const Vec3d zCol = occ.world.transformVector({0.0, 0.0, 1.0});
        const f64 sx = length(xCol), sy = length(yCol), sz = length(zCol);
        const bool nonZeroCols = (sx > 1e-9 && sy > 1e-9 && sz > 1e-9);
        const Vec3d nx = nonZeroCols ? (xCol * (1.0 / sx)) : Vec3d{};
        const Vec3d ny = nonZeroCols ? (yCol * (1.0 / sy)) : Vec3d{};
        const Vec3d nz = nonZeroCols ? (zCol * (1.0 / sz)) : Vec3d{};
        const bool orthogonal = nonZeroCols && std::abs(dot(nx, ny)) < 1e-4 &&
                                std::abs(dot(ny, nz)) < 1e-4 && std::abs(dot(nz, nx)) < 1e-4;
        const bool uniformRigid = (orthogonal && std::abs(sx - sy) <= sx * 1e-4 && std::abs(sx - sz) <= sx * 1e-4 &&
                                   occ.world.determinant3x3() > 0.0);

        // 1. Analytic ParamSolid B-Rep surfaces (SPHERICAL_SURFACE, CYLINDRICAL_SURFACE, exact 6-PLANE Cube)!
        if (alive && kind == EntityKind::ParamSolid && uniformRigid) {
            if (const auto* pd = scene.paramSolidDesc(owner)) {
                const f64 scaleMm = sx * sceneToMmScale;
                const Vec3d wOrig = occ.world.transformPoint({0.0, 0.0, 0.0}) * sceneToMmScale;
                if (!std::isfinite(scaleMm) || !fin3(wOrig)) return false;
                const Vec3d wX = safeUnit(xCol), wY = safeUnit(yCol), wZ = safeUnit(zCol);
                std::vector<u32> analyticFaces;

                if (pd->shape == SplineShapeType::Sphere) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
                    if (!std::isfinite(rMm)) return false;
                    const Vec3d cen = wOrig + wY * rMm;
                    const u32 idAx = emitAxis2(cen, wY, wX);
                    const u32 idSph = allocId();
                    data << "#" << idSph << "=SPHERICAL_SURFACE('',#" << idAx << "," << rMm << ");\n";
                    const u32 idFace = allocId();
                    data << "#" << idFace << "=ADVANCED_FACE('',(),#" << idSph << ",.T.);\n";
                    analyticFaces.push_back(idFace);
                } else if (pd->shape == SplineShapeType::Cylinder || pd->shape == SplineShapeType::Tube) {
                    const f64 rOut = ((pd->shape == SplineShapeType::Tube) ? pd->outerDiameter : pd->diameter) * 0.5 * scaleMm;
                    const f64 hMm  = pd->height * scaleMm;
                    if (!std::isfinite(rOut) || !std::isfinite(hMm)) return false;
                    const Vec3d botC = wOrig;
                    const Vec3d topC = wOrig + wY * hMm;
                    const u32 idAx = emitAxis2(botC, wY, wX);
                    const u32 idCyl = allocId();
                    data << "#" << idCyl << "=CYLINDRICAL_SURFACE('',#" << idAx << "," << rOut << ");\n";
                    const u32 loopBot = emitCircleEdgeLoop(botC, wY, wX, rOut, false);
                    const u32 loopTop = emitCircleEdgeLoop(topC, wY, wX, rOut, true);
                    const u32 fb1 = allocId(), fb2 = allocId(), fCyl = allocId();
                    data << "#" << fb1  << "=FACE_BOUND('',#" << loopBot << ",.T.);\n";
                    data << "#" << fb2  << "=FACE_BOUND('',#" << loopTop << ",.T.);\n";
                    data << "#" << fCyl << "=ADVANCED_FACE('',(#" << fb1 << ",#" << fb2 << "),#" << idCyl << ",.T.);\n";
                    analyticFaces.push_back(fCyl);

                    u32 inBot = 0u, inTop = 0u;
                    bool hasInner = false;
                    if (pd->shape == SplineShapeType::Tube && pd->innerDiameter > 1e-5) {
                        const f64 rIn = pd->innerDiameter * 0.5 * scaleMm;
                        if (!std::isfinite(rIn)) return false;
                        const u32 idCylIn = allocId();
                        data << "#" << idCylIn << "=CYLINDRICAL_SURFACE('',#" << idAx << "," << rIn << ");\n";
                        inBot = emitCircleEdgeLoop(botC, wY, wX, rIn, true);
                        inTop = emitCircleEdgeLoop(topC, wY, wX, rIn, false);
                        hasInner = true;
                        const u32 ifb1 = allocId(), ifb2 = allocId(), fCylIn = allocId();
                        data << "#" << ifb1   << "=FACE_BOUND('',#" << inBot << ",.T.);\n";
                        data << "#" << ifb2   << "=FACE_BOUND('',#" << inTop << ",.T.);\n";
                        data << "#" << fCylIn << "=ADVANCED_FACE('',(#" << ifb1 << ",#" << ifb2 << "),#" << idCylIn << ",.F.);\n";
                        analyticFaces.push_back(fCylIn);
                    }
                    // Bottom & Top analytic planar caps (with inner bore FACE_BOUND on hollow Tubes)
                    const u32 axBot = emitAxis2(botC, wY * -1.0, wX);
                    const u32 plBot = allocId(), boBot = allocId(), fBot = allocId();
                    data << "#" << plBot << "=PLANE('',#" << axBot << ");\n";
                    data << "#" << boBot << "=FACE_OUTER_BOUND('',#" << loopBot << ",.T.);\n";
                    if (hasInner) {
                        const u32 ibBot = allocId();
                        data << "#" << ibBot << "=FACE_BOUND('',#" << inBot << ",.T.);\n";
                        data << "#" << fBot  << "=ADVANCED_FACE('',(#" << boBot << ",#" << ibBot << "),#" << plBot << ",.T.);\n";
                    } else {
                        data << "#" << fBot  << "=ADVANCED_FACE('',(#" << boBot << "),#" << plBot << ",.T.);\n";
                    }
                    analyticFaces.push_back(fBot);

                    const u32 axTop = emitAxis2(topC, wY, wX);
                    const u32 plTop = allocId(), boTop = allocId(), fTop = allocId();
                    data << "#" << plTop << "=PLANE('',#" << axTop << ");\n";
                    data << "#" << boTop << "=FACE_OUTER_BOUND('',#" << loopTop << ",.T.);\n";
                    if (hasInner) {
                        const u32 ibTop = allocId();
                        data << "#" << ibTop << "=FACE_BOUND('',#" << inTop << ",.T.);\n";
                        data << "#" << fTop  << "=ADVANCED_FACE('',(#" << boTop << ",#" << ibTop << "),#" << plTop << ",.T.);\n";
                    } else {
                        data << "#" << fTop  << "=ADVANCED_FACE('',(#" << boTop << "),#" << plTop << ",.T.);\n";
                    }
                    analyticFaces.push_back(fTop);
                } else if (pd->shape == SplineShapeType::Capsule) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
                    const f64 cylH = std::max(0.0, pd->totalHeight - pd->diameter) * scaleMm;
                    if (!std::isfinite(rMm) || !std::isfinite(cylH)) return false;
                    const Vec3d botC = wOrig + wY * rMm;
                    const Vec3d topC = botC + wY * cylH;
                    const u32 idAxB = emitAxis2(botC, wY, wX);
                    const u32 idAxT = emitAxis2(topC, wY, wX);
                    const u32 idCyl = allocId(), fCyl = allocId();
                    data << "#" << idCyl << "=CYLINDRICAL_SURFACE('',#" << idAxB << "," << rMm << ");\n";
                    const u32 lBot = emitCircleEdgeLoop(botC, wY, wX, rMm, false);
                    const u32 lTop = emitCircleEdgeLoop(topC, wY, wX, rMm, true);
                    const u32 fb1 = allocId(), fb2 = allocId();
                    data << "#" << fb1  << "=FACE_BOUND('',#" << lBot << ",.T.);\n";
                    data << "#" << fb2  << "=FACE_BOUND('',#" << lTop << ",.T.);\n";
                    data << "#" << fCyl << "=ADVANCED_FACE('',(#" << fb1 << ",#" << fb2 << "),#" << idCyl << ",.T.);\n";
                    analyticFaces.push_back(fCyl);
                    const u32 sBot = allocId(), fSBot = allocId();
                    data << "#" << sBot  << "=SPHERICAL_SURFACE('',#" << idAxB << "," << rMm << ");\n";
                    data << "#" << fSBot << "=ADVANCED_FACE('',(#" << fb1 << "),#" << sBot << ",.T.);\n";
                    analyticFaces.push_back(fSBot);
                    const u32 sTop = allocId(), fSTop = allocId();
                    data << "#" << sTop  << "=SPHERICAL_SURFACE('',#" << idAxT << "," << rMm << ");\n";
                    data << "#" << fSTop << "=ADVANCED_FACE('',(#" << fb2 << "),#" << sTop << ",.T.);\n";
                    analyticFaces.push_back(fSTop);
                } else if (pd->shape == SplineShapeType::Cube) {
                    const f64 dx = pd->sizeX * scaleMm, dy = pd->sizeY * scaleMm, dz = pd->sizeZ * scaleMm;
                    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)) return false;
                    std::vector<Vec3d> c = {
                        wOrig, wOrig + wX * dx, wOrig + wX * dx + wY * dy, wOrig + wY * dy,
                        wOrig + wZ * dz, wOrig + wX * dx + wZ * dz, wOrig + wX * dx + wY * dy + wZ * dz, wOrig + wY * dy + wZ * dz
                    };
                    std::vector<u32> cpId(8), vpId(8);
                    for (int i = 0; i < 8; ++i) {
                        cpId[i] = emitPoint(c[i]);
                        vpId[i] = allocId();
                        data << "#" << vpId[i] << "=VERTEX_POINT('',#" << cpId[i] << ");\n";
                    }
                    std::unordered_map<u64, CachedEdge> cubeEdges;
                    constexpr u32 kQuads[6][4] = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{2,3,7,6},{1,2,6,5},{0,4,7,3}};
                    for (const auto& q : kQuads) {
                        const Vec3d n = normalize(cross(c[q[1]] - c[q[0]], c[q[2]] - c[q[0]]));
                        const u32 idAx = emitAxis2(c[q[0]], n, c[q[1]] - c[q[0]]);
                        const u32 idPl = allocId();
                        data << "#" << idPl << "=PLANE('',#" << idAx << ");\n";
                        const u32 idLp = emitLinearEdgeLoop(c, cpId, vpId, cubeEdges, q);
                        const u32 idBd = allocId(), idFc = allocId();
                        data << "#" << idBd << "=FACE_OUTER_BOUND('',#" << idLp << ",.T.);\n";
                        data << "#" << idFc << "=ADVANCED_FACE('',(#" << idBd << "),#" << idPl << ",.T.);\n";
                        analyticFaces.push_back(idFc);
                    }
                }
                if (!analyticFaces.empty()) {
                    const u32 idShell = allocId();
                    data << "#" << idShell << "=CLOSED_SHELL('',(";
                    for (size_t fi = 0; fi < analyticFaces.size(); ++fi) {
                        if (fi > 0) data << ",";
                        data << "#" << analyticFaces[fi];
                    }
                    data << "));\n";
                    const u32 idBrep = allocId();
                    data << "#" << idBrep << "=MANIFOLD_SOLID_BREP('" << partName << "',#" << idShell << ");\n";
                    brepIds.push_back(idBrep);
                    totalFaces += static_cast<u32>(analyticFaces.size());
                    continue;
                }
            }
        }

        // 2. Analytic Bicubic B_SPLINE_SURFACE_WITH_KNOTS for SplinePatch / surface Spline quad cells!
        if (alive && (kind == EntityKind::SplinePatch || kind == EntityKind::Spline)) {
            std::vector<SplineCageData> cages;
            if (kind == EntityKind::Spline) {
                if (const auto* sd = scene.splineData(owner); sd && sd->isSurfacePatch && !sd->cage.vertices.empty()) {
                    cages.push_back(sd->cage);
                }
            } else {
                if (const auto* ownSd = scene.splineData(owner); ownSd && !ownSd->cage.vertices.empty()) {
                    cages.push_back(ownSd->cage);
                }
                const u32 ownerSlot = scene.toDense(owner);
                const Mat4d invOwnerW = Mat4d::inverseAffine(scene.worldTransforms()[ownerSlot]);
                auto appendChildCage = [&](const SplineCageData& src, const Mat4d& srcWorld) {
                    if (src.vertices.empty()) return;
                    SplineCageData c = src;
                    const Mat4d rel = Mat4d::mulAffine(invOwnerW, srcWorld);
                    for (auto& v : c.vertices) v.pos = rel.transformPoint(v.pos);
                    for (auto& s : c.segments) {
                        s.ha = rel.transformVector(s.ha);
                        s.hb = rel.transformVector(s.hb);
                    }
                    cages.push_back(std::move(c));
                };
                auto collectChildCages = [&](const auto& self, EntityId cur, const Mat4d& prefix, u32 depth) -> void {
                    if (depth > 6u || !scene.isAlive(cur)) return;
                    const u32 cs = scene.toDense(cur);
                    const EntityKind ck = scene.kinds()[cs];
                    if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline) {
                        if (const auto* sd = scene.splineData(cur)) {
                            appendChildCage(sd->cage, Mat4d::mulAffine(prefix, scene.worldTransforms()[cs]));
                        }
                    } else if (ck == EntityKind::Instance && (scene.flags()[cs] & kEntityEnabled)) {
                        if (const auto* ip = scene.instanceParams(cur); ip && ip->sourceGuid.isValid()) {
                            const EntityId src = scene.findByGuid(ip->sourceGuid);
                            if (src.isValid() && src != cur && !scene.isAncestorOf(src, cur)) {
                                const u32 ss = scene.toDense(src);
                                const Mat4d srcPivotW = Mat4d::mulAffine(scene.worldTransforms()[ss], scene.localPivots()[ss]);
                                const Mat4d instPrefix = Mat4d::mulAffine(
                                    Mat4d::mulAffine(prefix, scene.worldTransforms()[cs]),
                                    Mat4d::inverseAffine(srcPivotW));
                                self(self, src, instPrefix, depth + 1u);
                            }
                        }
                    }
                };
                for (EntityId child : scene.childrenOf(owner)) {
                    collectChildCages(collectChildCages, child, Mat4d::identity(), 0u);
                }
            }

            if (!cages.empty()) {
                std::vector<std::vector<SplineCell>> cageCells;
                cageCells.reserve(cages.size());
                bool allSimpleQuads = true;
                size_t totalQuadCells = 0;
                for (const auto& cage : cages) {
                    std::vector<SplineCell> cells = resolveSplineCells(cage);
                    if (cells.empty()) { allSimpleQuads = false; break; }
                    for (const auto& cell : cells) {
                        if (cell.loops.size() != 1u || cell.loops[0].size() != 4u) {
                            allSimpleQuads = false;
                            break;
                        }
                        ++totalQuadCells;
                    }
                    if (!allSimpleQuads) break;
                    cageCells.push_back(std::move(cells));
                }

                if (allSimpleQuads && totalQuadCells > 0) {
                    const bool faceSense = (occ.world.determinant3x3() >= 0.0);
                    std::vector<u32> nurbsFaces;
                    nurbsFaces.reserve(totalQuadCells);
                    for (size_t ci = 0; ci < cages.size(); ++ci) {
                        const auto& cage  = cages[ci];
                        const auto& cells = cageCells[ci];
                        auto evalEdgeRef = [&](const SplineCellEdgeRef& ref, bool flipDir, Vec3d outC[4]) -> bool {
                            if (ref.edge >= cage.segments.size()) return false;
                            const auto& s = cage.segments[ref.edge];
                            if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) return false;
                            const Vec3d localA = cage.vertices[s.a].pos;
                            const Vec3d localB = cage.vertices[s.b].pos;
                            const Vec3d pa = occ.world.transformPoint(localA) * sceneToMmScale;
                            const Vec3d pb = occ.world.transformPoint(localB) * sceneToMmScale;
                            const bool straight = (length(s.ha) < 1e-12 && length(s.hb) < 1e-12);
                            const Vec3d ha = straight ? (pa + (pb - pa) * (1.0 / 3.0)) : (occ.world.transformPoint(localA + s.ha) * sceneToMmScale);
                            const Vec3d hb = straight ? (pa + (pb - pa) * (2.0 / 3.0)) : (occ.world.transformPoint(localB + s.hb) * sceneToMmScale);
                            if (!fin3(pa) || !fin3(pb) || !fin3(ha) || !fin3(hb)) { hadNonFinite = true; return false; }
                            const bool rev = (ref.reversed != flipDir);
                            if (!rev) { outC[0] = pa; outC[1] = ha; outC[2] = hb; outC[3] = pb; }
                            else      { outC[0] = pb; outC[1] = hb; outC[2] = ha; outC[3] = pa; }
                            return true;
                        };
                        for (const auto& cell : cells) {
                            const auto& lp = cell.loops[0];
                            // Loop edges: lp[0]=bottom (0->1), lp[1]=right (1->2), lp[2]=top (2->3 -> flip for 3->2), lp[3]=left (3->0 -> flip for 0->3)
                            Vec3d b0[4], b1[4], l0[4], r0[4];
                            if (!evalEdgeRef(lp[0], false, b0) || !evalEdgeRef(lp[1], false, r0) ||
                                !evalEdgeRef(lp[2], true,  b1) || !evalEdgeRef(lp[3], true,  l0)) continue;
                            Vec3d P[4][4]{};
                            for (int i = 0; i < 4; ++i) { P[i][0] = b0[i]; P[i][3] = b1[i]; }
                            for (int j = 0; j < 4; ++j) { P[0][j] = l0[j]; P[3][j] = r0[j]; }
                            for (int i = 1; i <= 2; ++i) {
                                const f64 u = static_cast<f64>(i) / 3.0;
                                for (int j = 1; j <= 2; ++j) {
                                    const f64 v = static_cast<f64>(j) / 3.0;
                                    const Vec3d linU = l0[j] * (1.0 - u) + r0[j] * u;
                                    const Vec3d linV = b0[i] * (1.0 - v) + b1[i] * v;
                                    const Vec3d bil  = b0[0] * ((1.0 - u) * (1.0 - v)) + b0[3] * (u * (1.0 - v)) +
                                                       b1[0] * ((1.0 - u) * v) + b1[3] * (u * v);
                                    P[i][j] = linU + linV - bil;
                                }
                            }
                            u32 pIds[4][4]{};
                            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) pIds[i][j] = emitPoint(P[i][j]);
                            const u32 idSurf = allocId();
                            data << "#" << idSurf << "=B_SPLINE_SURFACE_WITH_KNOTS('',3,3,(";
                            for (int i = 0; i < 4; ++i) {
                                if (i > 0) data << ",";
                                data << "(";
                                for (int j = 0; j < 4; ++j) {
                                    if (j > 0) data << ",";
                                    data << "#" << pIds[i][j];
                                }
                                data << ")";
                            }
                            data << "),.UNSPECIFIED.,.F.,.F.,.F.,(4,4),(4,4),(0.0,1.0),(0.0,1.0),.PIECEWISE_BEZIER_KNOTS.);\n";
                            const u32 idFace = allocId();
                            data << "#" << idFace << "=ADVANCED_FACE('',(),#" << idSurf << "," << (faceSense ? ".T." : ".F.") << ");\n";
                            nurbsFaces.push_back(idFace);
                        }
                    }
                    if (!nurbsFaces.empty()) {
                        const u32 idShell = allocId();
                        data << "#" << idShell << "=OPEN_SHELL('',(";
                        for (size_t fi = 0; fi < nurbsFaces.size(); ++fi) {
                            if (fi > 0) data << ",";
                            data << "#" << nurbsFaces[fi];
                        }
                        data << "));\n";
                        const u32 idBrep = allocId();
                        data << "#" << idBrep << "=SHELL_BASED_SURFACE_MODEL('" << partName << "',(#" << idShell << "));\n";
                        brepIds.push_back(idBrep);
                        totalFaces += static_cast<u32>(nurbsFaces.size());
                        continue;
                    }
                }
            }
        }

        // 3. General Polygon Mesh Faceted B-Rep fallback (PLANE ADVANCED_FACE CLOSED_SHELL)
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;

        const bool flip = (occ.world.determinant3x3() < 0.0);
        std::vector<Vec3d> wPts(cm.positions.size());
        std::vector<u32> ptIds(cm.positions.size());
        std::vector<u32> vpIds(cm.positions.size());
        for (size_t v = 0; v < cm.positions.size(); ++v) {
            const Vec3f& p = cm.positions[v];
            wPts[v]  = occ.world.transformPoint({p.x, p.y, p.z}) * sceneToMmScale;
            if (!fin3(wPts[v])) return false;
            ptIds[v] = emitPoint(wPts[v]);
            vpIds[v] = allocId();
            data << "#" << vpIds[v] << "=VERTEX_POINT('',#" << ptIds[v] << ");\n";
        }

        std::unordered_map<u64, CachedEdge> meshEdges;
        std::vector<u32> faceIds;
        const size_t tc = cm.indices.size() / 3;
        faceIds.reserve(tc);
        for (size_t t = 0; t < tc; ++t) {
            const u32 i0 = cm.indices[t * 3 + 0];
            const u32 i1 = cm.indices[t * 3 + (flip ? 2 : 1)];
            const u32 i2 = cm.indices[t * 3 + (flip ? 1 : 2)];
            if (i0 >= wPts.size() || i1 >= wPts.size() || i2 >= wPts.size()) continue;
            const Vec3d e1 = wPts[i1] - wPts[i0];
            const Vec3d e2 = wPts[i2] - wPts[i0];
            if (!fin3(e1) || !fin3(e2)) return false;
            Vec3d n = cross(e1, e2);
            const f64 nl = std::hypot(n.x, n.y, n.z);
            if (!std::isfinite(nl) || nl < 1e-12) continue;
            n = n * (1.0 / nl);
            Vec3d refD = e1;
            const f64 rl = std::hypot(refD.x, refD.y, refD.z);
            refD = (std::isfinite(rl) && rl > 1e-12) ? (refD * (1.0 / rl)) : Vec3d{1.0, 0.0, 0.0};

            const u32 idDirN  = emitDir(n);
            const u32 idDirR  = emitDir(refD);
            const u32 idAx2   = allocId();
            const u32 idPlane = allocId();
            data << "#" << idAx2   << "=AXIS2_PLACEMENT_3D('',#" << ptIds[i0] << ",#" << idDirN << ",#" << idDirR << ");\n";
            data << "#" << idPlane << "=PLANE('',#" << idAx2 << ");\n";
            const u32 triRing[3] = {i0, i1, i2};
            const u32 idLoop  = emitLinearEdgeLoop(wPts, ptIds, vpIds, meshEdges, triRing);
            const u32 idBound = allocId();
            const u32 idFace  = allocId();
            data << "#" << idBound << "=FACE_OUTER_BOUND('',#" << idLoop << ",.T.);\n";
            data << "#" << idFace  << "=ADVANCED_FACE('',(#" << idBound << "),#" << idPlane << ",.T.);\n";
            faceIds.push_back(idFace);
            ++totalFaces;
        }
        if (faceIds.empty()) continue;

        const u32 idShell = allocId();
        data << "#" << idShell << "=CLOSED_SHELL('',(";
        for (size_t fi = 0; fi < faceIds.size(); ++fi) {
            if (fi > 0) data << ",";
            data << "#" << faceIds[fi];
        }
        data << "));\n";
        const u32 idBrep = allocId();
        data << "#" << idBrep << "=MANIFOLD_SOLID_BREP('" << partName << "',#" << idShell << ");\n";
        brepIds.push_back(idBrep);
    }

    if (hadNonFinite || brepIds.empty() || totalFaces == 0) return false;

    const u32 idShape = allocId();
    data << "#" << idShape << "=ADVANCED_BREP_SHAPE_REPRESENTATION('FrameScene',(";
    for (size_t i = 0; i < brepIds.size(); ++i) {
        if (i > 0) data << ",";
        data << "#" << brepIds[i];
    }
    data << "),#" << idUnitCtx << ");\n";

    std::ostringstream full;
    full << "ISO-10303-21;\n"
         << "HEADER;\n"
         << "FILE_DESCRIPTION(('Frame Native AP214 Faceted B-Rep'),'2;1');\n"
         << "FILE_NAME('scene.step','2026-01-01T00:00:00',('Frame'),('Frame'),'Frame Native','Frame Native','');\n"
         << "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\n"
         << "ENDSEC;\n"
         << "DATA;\n"
         << data.str()
         << "ENDSEC;\n"
         << "END-ISO-10303-21;\n";

    const std::string s = full.str();
    outBytes.assign(s.begin(), s.end());
    return true;
}

bool saveStepFile(const std::filesystem::path& path,
                  const SceneStore& scene,
                  std::span<const CanonicalMesh> meshes,
                  f64 sceneToMmScale,
                  std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)sceneToMmScale;
    if (outError) *outError = "Filesystem STEP I/O unavailable in WASM";
    return false;
#else
    std::vector<u8> bytes;
    if (!exportSceneToStepBytes(scene, meshes, bytes, sceneToMmScale)) {
        if (outError) *outError = "No mesh geometry available to export STEP";
        return false;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot write STEP file: " + pathToUtf8(path);
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
#endif
}

} // namespace frame::io
