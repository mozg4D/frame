#include "io/step_io.hpp"

#include "core/math.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <new>
#include <stdexcept>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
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

bool pointInTri2D(Vec2d p, Vec2d a, Vec2d b, Vec2d c) {
    auto cr = [](Vec2d u, Vec2d v) { return u.x * v.y - u.y * v.x; };
    const f64 c0 = cr(b - a, p - a);
    const f64 c1 = cr(c - b, p - b);
    const f64 c2 = cr(a - c, p - c);
    return (c0 >= -1e-10 && c1 >= -1e-10 && c2 >= -1e-10);
}

void triangulatePlanarFace(const Placement3D& pl,
                           const std::vector<std::vector<Vec3d>>& loops3d,
                           bool sameSense,
                           CanonicalMesh& outMesh) {
    if (loops3d.empty() || loops3d[0].size() < 3) return;

    std::vector<Vec2d> outer2;
    std::vector<Vec3d> outer3 = loops3d[0];
    outer2.reserve(outer3.size());
    for (const Vec3d& p : outer3) {
        const Vec3d lp = pl.toLocal(p);
        outer2.push_back({lp.x, lp.y});
    }
    if (signedArea2D(outer2) < 0.0) {
        std::reverse(outer2.begin(), outer2.end());
        std::reverse(outer3.begin(), outer3.end());
    }

    // Merge inner hole loops into outer polygon via minimum-distance bridge edges
    for (size_t hi = 1; hi < loops3d.size(); ++hi) {
        if (loops3d[hi].size() < 3) continue;
        std::vector<Vec3d> hole3 = loops3d[hi];
        std::vector<Vec2d> hole2;
        hole2.reserve(hole3.size());
        for (const Vec3d& p : hole3) {
            const Vec3d lp = pl.toLocal(p);
            hole2.push_back({lp.x, lp.y});
        }
        if (signedArea2D(hole2) > 0.0) { // Holes must be CW opposite to CCW outer
            std::reverse(hole2.begin(), hole2.end());
            std::reverse(hole3.begin(), hole3.end());
        }
        // Pick closest pair (outerIdx, holeIdx)
        size_t bestO = 0, bestH = 0;
        f64 bestD2 = 1e30;
        for (size_t oi = 0; oi < outer2.size(); ++oi) {
            for (size_t hj = 0; hj < hole2.size(); ++hj) {
                const Vec2d d = outer2[oi] - hole2[hj];
                const f64 d2 = d.x * d.x + d.y * d.y;
                if (d2 < bestD2) { bestD2 = d2; bestO = oi; bestH = hj; }
            }
        }
        std::vector<Vec2d> merged2;
        std::vector<Vec3d> merged3;
        merged2.reserve(outer2.size() + hole2.size() + 2);
        merged3.reserve(outer3.size() + hole3.size() + 2);
        for (size_t i = 0; i <= bestO; ++i) { merged2.push_back(outer2[i]); merged3.push_back(outer3[i]); }
        for (size_t k = 0; k <= hole2.size(); ++k) {
            const size_t idx = (bestH + k) % hole2.size();
            merged2.push_back(hole2[idx]);
            merged3.push_back(hole3[idx]);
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
        outMesh.indices.push_back(baseVert + a);
        outMesh.indices.push_back(baseVert + (sameSense ? b : c));
        outMesh.indices.push_back(baseVert + (sameSense ? c : b));
    };

    u32 guard = static_cast<u32>(idx.size() * 4u + 16u);
    while (idx.size() > 3 && guard-- > 0) {
        bool clipped = false;
        const size_t m = idx.size();
        for (size_t i = 0; i < m; ++i) {
            const u32 iPrev = idx[(i + m - 1) % m];
            const u32 iCurr = idx[i];
            const u32 iNext = idx[(i + 1) % m];
            const Vec2d a = outer2[iPrev], b = outer2[iCurr], c = outer2[iNext];
            const f64 cross2 = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (cross2 <= 1e-12) continue;

            bool hasInside = false;
            for (size_t j = 0; j < m; ++j) {
                const u32 vj = idx[j];
                if (vj == iPrev || vj == iCurr || vj == iNext) continue;
                const Vec2d p = outer2[vj];
                if (length(p - a) < 1e-9 || length(p - b) < 1e-9 || length(p - c) < 1e-9) continue;
                if (pointInTri2D(p, a, b, c)) { hasInside = true; break; }
            }
            if (!hasInside) {
                emitTri(iPrev, iCurr, iNext);
                idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped) {
            emitTri(idx[0], idx[1], idx[2]);
            idx.erase(idx.begin() + 1);
        }
    }
    if (idx.size() == 3) emitTri(idx[0], idx[1], idx[2]);
}

void emitParametricGrid(u32 nu, u32 nv, bool wrapU, bool flipWinding,
                        const std::vector<Vec3d>& gridPts, CanonicalMesh& outMesh) {
    if (nu < 2 || nv < 2 || gridPts.size() < static_cast<size_t>(nu) * nv) return;
    const u32 base = static_cast<u32>(outMesh.positions.size());
    for (const Vec3d& p : gridPts) {
        outMesh.positions.push_back({static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)});
    }
    const u32 uSegs = wrapU ? nu : (nu - 1u);
    for (u32 j = 0; j + 1 < nv; ++j) {
        for (u32 i = 0; i < uSegs; ++i) {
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

    // Gather all boundary points to infer parametric extent (u/v range) on analytic surfaces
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
            f64 a = std::atan2(lp.y, lp.x);
            if (a < 0.0) a += 2.0 * kPiD;
            angles.push_back(a);
        }
        if (zMax - zMin < 1e-9) return;
        std::sort(angles.begin(), angles.end());
        // Find largest angular gap to distinguish full 360 cylinder vs partial arc!
        f64 maxGap = 0.0;
        size_t gapIdx = 0;
        for (size_t i = 0; i < angles.size(); ++i) {
            const f64 a0 = angles[i];
            const f64 a1 = (i + 1 < angles.size()) ? angles[i + 1] : (angles[0] + 2.0 * kPiD);
            if (a1 - a0 > maxGap) { maxGap = a1 - a0; gapIdx = i; }
        }
        const bool fullWrap = (maxGap < 0.35 * kPiD);
        const f64 aStart = fullWrap ? 0.0 : angles[(gapIdx + 1) % angles.size()];
        const f64 aSpan  = fullWrap ? (2.0 * kPiD) : (2.0 * kPiD - maxGap);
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
        for (const Vec3d& wp : allPts) {
            const Vec3d lp = pl.toLocal(wp);
            zMin = std::min(zMin, lp.z); zMax = std::max(zMax, lp.z);
        }
        const u32 nu = 32u, nv = 2u;
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 z = zMin + (zMax - zMin) * static_cast<f64>(j);
            const f64 rz = std::max(0.0, r0 + z * std::tan(semiAngle));
            for (u32 i = 0; i < nu; ++i) {
                const f64 ang = 2.0 * kPiD * static_cast<f64>(i) / static_cast<f64>(nu);
                grid.push_back(pl.toWorld({rz * std::cos(ang), rz * std::sin(ang), z}));
            }
        }
        emitParametricGrid(nu, nv, true, !sameSense, grid, outMesh);
        return;
    }

    if (surf->type == "SPHERICAL_SURFACE" && surf->args.size() >= 3) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 r = surf->args[2].num * ev.unitScale;
        if (r < 1e-9) return;
        f64 phiMin = -0.5 * kPiD, phiMax = 0.5 * kPiD;
        if (!allPts.empty()) {
            f64 mn = +1e30, mx = -1e30;
            for (const Vec3d& wp : allPts) {
                const Vec3d lp = pl.toLocal(wp);
                const f64 p = std::asin(std::clamp(lp.z / r, -1.0, 1.0));
                mn = std::min(mn, p); mx = std::max(mx, p);
            }
            if (mx - mn > 0.05) { phiMin = mn; phiMax = mx; }
        }
        const u32 nu = 28u, nv = 14u;
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 phi = phiMin + (phiMax - phiMin) * static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            const f64 cp = std::cos(phi), sp = std::sin(phi);
            for (u32 i = 0; i < nu; ++i) {
                const f64 th = 2.0 * kPiD * static_cast<f64>(i) / static_cast<f64>(nu);
                grid.push_back(pl.toWorld({r * cp * std::cos(th), r * cp * std::sin(th), r * sp}));
            }
        }
        emitParametricGrid(nu, nv, true, !sameSense, grid, outMesh);
        return;
    }

    if (surf->type == "TOROIDAL_SURFACE" && surf->args.size() >= 4) {
        const Placement3D pl = ev.evalPlacement(surf->args[1].refId);
        const f64 R = surf->args[2].num * ev.unitScale;
        const f64 r = surf->args[3].num * ev.unitScale;
        if (R < 1e-9 || r < 1e-9) return;
        const u32 nu = 32u, nv = 16u;
        std::vector<Vec3d> grid;
        grid.reserve(static_cast<size_t>(nu) * nv);
        for (u32 j = 0; j < nv; ++j) {
            const f64 v = 2.0 * kPiD * static_cast<f64>(j) / static_cast<f64>(nv - 1u);
            const f64 cv = std::cos(v), sv = std::sin(v);
            for (u32 i = 0; i < nu; ++i) {
                const f64 u = 2.0 * kPiD * static_cast<f64>(i) / static_cast<f64>(nu);
                grid.push_back(pl.toWorld({(R + r * cv) * std::cos(u), (R + r * cv) * std::sin(u), r * sv}));
            }
        }
        emitParametricGrid(nu, nv, true, !sameSense, grid, outMesh);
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
                    const u32 sU = std::clamp<u32>(static_cast<u32>(nuCtrl * 4), 8u, 32u);
                    const u32 sV = std::clamp<u32>(static_cast<u32>(nvCtrl * 4), 8u, 32u);
                    const f64 u0 = knotsU[static_cast<size_t>(degU)], u1 = knotsU[static_cast<size_t>(nuCtrl)];
                    const f64 v0 = knotsV[static_cast<size_t>(degV)], v1 = knotsV[static_cast<size_t>(nvCtrl)];
                    std::vector<Vec3d> grid;
                    grid.reserve(static_cast<size_t>(sU) * sV);
                    std::vector<f64> bU, bV;
                    for (u32 j = 0; j < sV; ++j) {
                        const f64 v = v0 + (v1 - v0) * static_cast<f64>(j) / static_cast<f64>(sV - 1u);
                        evalBSplineBasis(degV, v, knotsV, nvCtrl, bV);
                        for (u32 i = 0; i < sU; ++i) {
                            const f64 u = u0 + (u1 - u0) * static_cast<f64>(i) / static_cast<f64>(sU - 1u);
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
                    emitParametricGrid(sU, sV, false, !sameSense, grid, outMesh);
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
    for (const auto& [id, e] : ents) {
        entityOrder.push_back(id);
        if (e.type == "MAPPED_ITEM") return fail("Unsupported STEP mapped assembly placement");
        for (const auto& v : e.args) if (!validValue(validValue, v)) return fail("Invalid STEP reference");
        for (const auto& part : e.parts) for (const auto& v : part.second) if (!validValue(validValue, v)) return fail("Invalid STEP reference");
        if (e.type == "CARTESIAN_POINT" || e.type == "VERTEX_POINT") { Vec3d p{}; if (!ev.evalPoint(id,p)) return fail("Invalid STEP point or cyclic point reference"); }
    }
    std::sort(entityOrder.begin(), entityOrder.end());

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
}

bool exportSceneToStepBytes(const SceneStore& scene,
                            std::span<const CanonicalMesh> meshes,
                            std::vector<u8>& outBytes,
                            f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);

    std::ostringstream data;
    data << std::setprecision(15);
    u32 nextId = 1;
    auto allocId = [&]() -> u32 { return nextId++; };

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
        const u32 id = allocId();
        data << "#" << id << "=CARTESIAN_POINT('',(" << sp.x << "," << sp.y << "," << sp.z << "));\n";
        return id;
    };
    auto emitDir = [&](Vec3d d) -> u32 {
        const Vec3d sd = toStep(d);
        const f64 l = length(sd);
        const Vec3d u = (l > 1e-12) ? (sd * (1.0 / l)) : Vec3d{0.0, 0.0, 1.0};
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
                const f64 segLen = std::max(length(diff), 1e-9);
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
        const Vec3d p0 = center + normalize(axisX) * radius;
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
        const bool uniformRigid = (sx > 1e-9 && std::abs(sx - sy) <= sx * 1e-4 && std::abs(sx - sz) <= sx * 1e-4 &&
                                   occ.world.determinant3x3() > 0.0);

        // 1. Analytic ParamSolid B-Rep surfaces (SPHERICAL_SURFACE, CYLINDRICAL_SURFACE, exact 6-PLANE Cube)!
        if (alive && kind == EntityKind::ParamSolid && uniformRigid) {
            if (const auto* pd = scene.paramSolidDesc(owner)) {
                const f64 scaleMm = sx * sceneToMmScale;
                const Vec3d wOrig = occ.world.transformPoint({0.0, 0.0, 0.0}) * sceneToMmScale;
                const Vec3d wX = normalize(xCol), wY = normalize(yCol), wZ = normalize(zCol);
                std::vector<u32> analyticFaces;

                if (pd->shape == SplineShapeType::Sphere) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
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

                    if (pd->shape == SplineShapeType::Tube && pd->innerDiameter > 1e-5) {
                        const f64 rIn = pd->innerDiameter * 0.5 * scaleMm;
                        const u32 idCylIn = allocId();
                        data << "#" << idCylIn << "=CYLINDRICAL_SURFACE('',#" << idAx << "," << rIn << ");\n";
                        const u32 inBot = emitCircleEdgeLoop(botC, wY, wX, rIn, true);
                        const u32 inTop = emitCircleEdgeLoop(topC, wY, wX, rIn, false);
                        const u32 ifb1 = allocId(), ifb2 = allocId(), fCylIn = allocId();
                        data << "#" << ifb1   << "=FACE_BOUND('',#" << inBot << ",.T.);\n";
                        data << "#" << ifb2   << "=FACE_BOUND('',#" << inTop << ",.T.);\n";
                        data << "#" << fCylIn << "=ADVANCED_FACE('',(#" << ifb1 << ",#" << ifb2 << "),#" << idCylIn << ",.F.);\n";
                        analyticFaces.push_back(fCylIn);
                    }
                    // Bottom & Top analytic planar caps
                    const u32 axBot = emitAxis2(botC, wY * -1.0, wX);
                    const u32 plBot = allocId(), boBot = allocId(), fBot = allocId();
                    data << "#" << plBot << "=PLANE('',#" << axBot << ");\n";
                    data << "#" << boBot << "=FACE_OUTER_BOUND('',#" << loopBot << ",.T.);\n";
                    data << "#" << fBot  << "=ADVANCED_FACE('',(#" << boBot << "),#" << plBot << ",.T.);\n";
                    analyticFaces.push_back(fBot);

                    const u32 axTop = emitAxis2(topC, wY, wX);
                    const u32 plTop = allocId(), boTop = allocId(), fTop = allocId();
                    data << "#" << plTop << "=PLANE('',#" << axTop << ");\n";
                    data << "#" << boTop << "=FACE_OUTER_BOUND('',#" << loopTop << ",.T.);\n";
                    data << "#" << fTop  << "=ADVANCED_FACE('',(#" << boTop << "),#" << plTop << ",.T.);\n";
                    analyticFaces.push_back(fTop);
                } else if (pd->shape == SplineShapeType::Capsule) {
                    const f64 rMm = pd->diameter * 0.5 * scaleMm;
                    const f64 cylH = std::max(0.0, pd->totalHeight - pd->diameter) * scaleMm;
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

        // 2. Analytic Bicubic B_SPLINE_SURFACE_WITH_KNOTS for SplinePatch quad cells!
        if (alive && (kind == EntityKind::SplinePatch || kind == EntityKind::Spline)) {
            if (const auto* sd = scene.splineData(owner); sd && sd->isSurfacePatch && !sd->cage.sourceCells.empty()) {
                std::vector<u32> nurbsFaces;
                const auto& cage = sd->cage;
                auto evalEdgeRef = [&](const SplineCellEdgeRef& ref, bool flipDir, Vec3d outC[4]) -> bool {
                    if (ref.edge >= cage.segments.size()) return false;
                    const auto& s = cage.segments[ref.edge];
                    if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) return false;
                    const Vec3d pa = occ.world.transformPoint(cage.vertices[s.a].pos) * sceneToMmScale;
                    const Vec3d pb = occ.world.transformPoint(cage.vertices[s.b].pos) * sceneToMmScale;
                    const Vec3d ha = occ.world.transformPoint(s.ha) * sceneToMmScale;
                    const Vec3d hb = occ.world.transformPoint(s.hb) * sceneToMmScale;
                    const bool rev = (ref.reversed != flipDir);
                    if (!rev) { outC[0] = pa; outC[1] = ha; outC[2] = hb; outC[3] = pb; }
                    else      { outC[0] = pb; outC[1] = hb; outC[2] = ha; outC[3] = pa; }
                    return true;
                };
                for (const auto& cell : cage.sourceCells) {
                    if (cell.loops.empty() || cell.loops[0].size() != 4) continue;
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
                    data << "#" << idFace << "=ADVANCED_FACE('',(),#" << idSurf << ",.T.);\n";
                    nurbsFaces.push_back(idFace);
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
            Vec3d n = cross(e1, e2);
            const f64 nl = length(n);
            if (nl < 1e-12) continue;
            n = n * (1.0 / nl);
            Vec3d refD = e1;
            const f64 rl = length(refD);
            refD = (rl > 1e-12) ? (refD * (1.0 / rl)) : Vec3d{1.0, 0.0, 0.0};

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

    if (brepIds.empty() || totalFaces == 0) return false;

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
}

} // namespace frame::io
