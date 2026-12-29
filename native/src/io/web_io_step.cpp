#include "io/web_io.hpp"

#include "geometry/cage_resolver.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::io {

namespace {

constexpr f64 kPi = 3.1415926535897932384626433832795;

struct StepVal {
    enum class Kind : u8 { Null, Ref, Enum, Num, Str, List, Typed };
    Kind kind = Kind::Null;
    u64 ref = 0;
    f64 num = 0.0;
    std::string str;   // Enum name, String text, or Typed wrapper name
    std::span<const StepVal> list; // List elements, or Typed inner args (size 1: the value)
};

struct StepComp {
    std::string type;
    std::span<const StepVal> args;
};

struct StepEntity {
    u64 id = 0;
    std::vector<StepComp> components;
};

struct StepCtx {
    std::string_view text;
    size_t at = 0;
    // Nested lists borrow flat storage. Neither reading nor releasing a
    // deeply nested value recurses on the host stack.
    std::vector<std::vector<StepVal>> lists;
    std::vector<u64> refs;
    std::string error;

    bool fail(std::string_view msg) {
        if (error.empty()) {
            error = "STEP: ";
            error.append(msg);
        }
        return false;
    }

    bool skipSpace() {
        while (at < text.size()) {
            while (at < text.size() && static_cast<u8>(text[at]) <= 32u) ++at;
            if (at + 1 < text.size() && text[at] == '/' && text[at + 1] == '*') {
                const size_t end = text.find("*/", at + 2);
                if (end == std::string_view::npos) return fail("unterminated comment");
                at = end + 2;
            } else {
                break;
            }
        }
        return true;
    }

    bool startsWith(std::string_view s) const {
        return text.size() - at >= s.size() && std::memcmp(text.data() + at, s.data(), s.size()) == 0;
    }

    bool take(std::string_view s) {
        if (!skipSpace()) return false;
        if (!startsWith(s)) return fail("expected " + std::string(s) + " at " + std::to_string(at));
        at += s.size();
        return true;
    }

    bool parseWord(std::string& out) {
        if (!skipSpace()) return false;
        const size_t start = at;
        if (at < text.size()) {
            const char c = text[at];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
                ++at;
                while (at < text.size()) {
                    const char d = text[at];
                    if ((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '_') ++at;
                    else break;
                }
            }
        }
        if (at == start) return fail("expected entity at " + std::to_string(at));
        out.resize(at - start);
        for (size_t i = 0; i < out.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(text[start + i]);
            out[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : static_cast<char>(c);
        }
        return true;
    }

    static void appendUtf8(std::string& out, u32 cp) {
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    static int hexVal(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    static std::string decodeStepX2(std::string_view raw) {
        std::string out;
        out.reserve(raw.size());
        size_t i = 0;
        while (i < raw.size()) {
            if (i + 4 <= raw.size() && raw[i] == '\\' && (raw[i + 1] == 'X' || raw[i + 1] == 'x') &&
                raw[i + 2] == '2' && raw[i + 3] == '\\') {
                size_t j = i + 4;
                while (j < raw.size() && hexVal(raw[j]) >= 0) ++j;
                if (j > i + 4 && j + 4 <= raw.size() && raw[j] == '\\' &&
                    (raw[j + 1] == 'X' || raw[j + 1] == 'x') && raw[j + 2] == '0' && raw[j + 3] == '\\') {
                    const size_t hexStart = i + 4;
                    const size_t hexLen = j - hexStart;
                    for (size_t k = 0; k + 4 <= hexLen; k += 4) {
                        const u32 cu = static_cast<u32>((hexVal(raw[hexStart + k]) << 12) |
                                                        (hexVal(raw[hexStart + k + 1]) << 8) |
                                                        (hexVal(raw[hexStart + k + 2]) << 4) |
                                                        hexVal(raw[hexStart + k + 3]));
                        if (cu >= 0xD800u && cu <= 0xDBFFu && k + 8 <= hexLen) {
                            const u32 lo = static_cast<u32>((hexVal(raw[hexStart + k + 4]) << 12) |
                                                            (hexVal(raw[hexStart + k + 5]) << 8) |
                                                            (hexVal(raw[hexStart + k + 6]) << 4) |
                                                            hexVal(raw[hexStart + k + 7]));
                            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                                appendUtf8(out, 0x10000u + ((cu - 0xD800u) << 10) + (lo - 0xDC00u));
                                k += 4;
                                continue;
                            }
                        }
                        appendUtf8(out, cu);
                    }
                    i = j + 4;
                    continue;
                }
            }
            out.push_back(raw[i++]);
        }
        return out;
    }

    bool parseAtom(StepVal& out) {
        if (!skipSpace()) return false;
        if (at >= text.size()) return fail("unexpected end of file");
        const char c = text[at];
        if (c == '(') {
            ++at;
            out.kind = StepVal::Kind::List;
            return true;
        }
        if (c == '\'') {
            ++at;
            std::string raw;
            bool closed = false;
            while (at < text.size()) {
                const char q = text[at++];
                if (q == '\'') {
                    if (at < text.size() && text[at] == '\'') {
                        raw.push_back('\'');
                        ++at;
                    } else {
                        closed = true;
                        break;
                    }
                } else {
                    raw.push_back(q);
                }
            }
            if (!closed) return fail("unterminated string");
            out = StepVal{};
            out.kind = StepVal::Kind::Str;
            out.str = decodeStepX2(raw);
            return true;
        }
        if (c == '#') {
            ++at;
            const size_t start = at;
            u64 ref = 0;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
                const u64 d = static_cast<u64>(text[at] - '0');
                if (ref > (9007199254740991ull - d) / 10ull) return fail("invalid reference number");
                ref = ref * 10ull + d;
                ++at;
            }
            if (at == start) return fail("invalid reference");
            if (ref < 1ull) return fail("invalid reference number");
            out = StepVal{};
            out.kind = StepVal::Kind::Ref;
            out.ref = ref;
            return true;
        }
        if (c == '$' || c == '*') {
            ++at;
            out = StepVal{};
            out.kind = StepVal::Kind::Null;
            return true;
        }
        // Enum: .WORD.
        if (c == '.') {
            size_t j = at + 1;
            while (j < text.size()) {
                const char d = text[j];
                if ((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '_') ++j;
                else break;
            }
            if (j > at + 1 && j < text.size() && text[j] == '.') {
                out = StepVal{};
                out.kind = StepVal::Kind::Enum;
                out.str.resize(j - (at + 1));
                for (size_t k = 0; k < out.str.size(); ++k) {
                    const unsigned char ch = static_cast<unsigned char>(text[at + 1 + k]);
                    out.str[k] = (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : static_cast<char>(ch);
                }
                at = j + 1;
                return true;
            }
        }
        // Number: [+-]?(?:\d+\.?\d*|\.\d+)(?:[ED][+-]?\d+)?
        {
            size_t j = at;
            if (j < text.size() && (text[j] == '+' || text[j] == '-')) ++j;
            const size_t digitsStart = j;
            bool hasInt = false, hasFrac = false;
            while (j < text.size() && text[j] >= '0' && text[j] <= '9') { hasInt = true; ++j; }
            if (j < text.size() && text[j] == '.') {
                ++j;
                while (j < text.size() && text[j] >= '0' && text[j] <= '9') { hasFrac = true; ++j; }
            }
            if ((hasInt || hasFrac) && j > digitsStart) {
                size_t endNum = j;
                if (j < text.size() && (text[j] == 'E' || text[j] == 'e' || text[j] == 'D' || text[j] == 'd')) {
                    size_t ePos = j + 1;
                    if (ePos < text.size() && (text[ePos] == '+' || text[ePos] == '-')) ++ePos;
                    const size_t expStart = ePos;
                    while (ePos < text.size() && text[ePos] >= '0' && text[ePos] <= '9') ++ePos;
                    if (ePos > expStart) endNum = ePos;
                }
                std::string numStr(text.data() + at, endNum - at);
                for (char& ch : numStr) if (ch == 'D' || ch == 'd') ch = 'E';
                char* endPtr = nullptr;
                const f64 x = std::strtod(numStr.c_str(), &endPtr);
                if (!endPtr || endPtr != numStr.c_str() + numStr.size() || !std::isfinite(x)) {
                    return fail("non-finite number");
                }
                at = endNum;
                out = StepVal{};
                out.kind = StepVal::Kind::Num;
                out.num = x;
                return true;
            }
        }
        out.kind = StepVal::Kind::Typed;
        return parseWord(out.str) && take("(");
    }

    bool parseValue(StepVal& out) {
        struct List { StepVal* owner; std::vector<StepVal> elements; };
        std::vector<List> stack;
        StepVal* v = &out;
        for (;;) {
            if (!parseAtom(*v)) return false;
            if (v->kind == StepVal::Kind::Ref && !stack.empty()) refs.push_back(v->ref);
            if (v->kind == StepVal::Kind::List || v->kind == StepVal::Kind::Typed) {
                if (!skipSpace()) return false;
                if (at >= text.size()) return fail("unexpected end of file");
                if (text[at] != ')') {
                    stack.push_back({v, {}});
                    v = &stack.back().elements.emplace_back();
                    continue;
                }
                ++at;
            }
            while (!stack.empty()) {
                if (!skipSpace()) return false;
                if (at < text.size() && text[at] == ',') {
                    ++at;
                    v = &stack.back().elements.emplace_back();
                    break;
                }
                if (!take(")")) return false;
                auto& list = stack.back();
                list.owner->list = lists.emplace_back(std::move(list.elements));
                stack.pop_back();
            }
            if (stack.empty()) return true;
        }
    }
};

struct Placement {
    Vec3d origin{};
    Vec3d x{};
    Vec3d y{};
    Vec3d z{};

    Vec3d world(const Vec3d& p) const {
        return origin + x * p.x + y * p.y + z * p.z;
    }
    Vec3d local(const Vec3d& p) const {
        const Vec3d d = p - origin;
        return {dot(d, x), dot(d, y), dot(d, z)};
    }
};

struct BSplineData {
    int p = 1;
    int q = 0;
    bool surface = false;
    u32 rows = 0;
    u32 cols = 0;
    std::vector<Vec3d> cp;     // rows * (surface ? cols : 1)
    std::vector<f64> weights;  // empty if non-rational
    std::vector<f64> U;
    std::vector<f64> V;
    f64 uMin = 0.0, uMax = 1.0;
    f64 vMin = 0.0, vMax = 1.0;

    static void evalBasis(f64 t, int degree, const std::vector<f64>& K, int count,
                          int& outLo, f64 outN[17]) {
        if (t < K[static_cast<size_t>(degree)]) t = K[static_cast<size_t>(degree)];
        if (t > K[static_cast<size_t>(count)]) t = K[static_cast<size_t>(count)];
        int lo = degree, hi = count;
        if (t == K[static_cast<size_t>(count)]) {
            lo = count - 1;
        } else {
            while (hi - lo > 1) {
                const int m = (lo + hi) >> 1;
                if (t < K[static_cast<size_t>(m)]) hi = m;
                else lo = m;
            }
        }
        f64 left[18]{}, right[18]{};
        outN[0] = 1.0;
        for (int j = 1; j <= degree; ++j) {
            left[j] = t - K[static_cast<size_t>(lo + 1 - j)];
            right[j] = K[static_cast<size_t>(lo + j)] - t;
            f64 saved = 0.0;
            for (int i = 0; i < j; ++i) {
                const f64 den = right[i + 1] + left[j - i];
                const f64 temp = outN[i] / (den != 0.0 ? den : 1.0);
                outN[i] = saved + right[i + 1] * temp;
                saved = left[j - i] * temp;
            }
            outN[j] = saved;
        }
        outLo = lo;
    }

    bool evaluate(f64 u, f64 v, Vec3d& out) const {
        int loU = 0;
        f64 Nu[17]{};
        evalBasis(u, p, U, static_cast<int>(rows), loU, Nu);
        int loV = 0;
        f64 Nv[17]{};
        int nV = 1;
        if (surface) {
            evalBasis(v, q, V, static_cast<int>(cols), loV, Nv);
            nV = q + 1;
        } else {
            Nv[0] = 1.0;
            loV = 0;
        }
        Vec3d acc{0.0, 0.0, 0.0};
        f64 sum = 0.0;
        const bool rat = !weights.empty();
        for (int a = 0; a <= p; ++a) {
            const int i = loU - p + a;
            const f64 wa = Nu[a];
            for (int b = 0; b < nV; ++b) {
                const int j = surface ? (loV - q + b) : 0;
                const size_t idx = surface ? (static_cast<size_t>(i) * cols + static_cast<size_t>(j))
                                           : static_cast<size_t>(i);
                const f64 w = wa * Nv[b] * (rat ? weights[idx] : 1.0);
                sum += w;
                acc = acc + cp[idx] * w;
            }
        }
        if (!(sum > 0.0)) return false;
        out = acc * (1.0 / sum);
        return true;
    }
};

struct StepCurve {
    enum class Kind : u8 { Line, Conic, BSpline };
    Kind kind = Kind::Line;
    Vec3d lineP{};
    Vec3d lineD{};
    Placement f{};
    f64 rx = 1.0, ry = 1.0;
    BSplineData bs{};
    f64 rangeA = 0.0, rangeB = 1.0;
    f64 period = 0.0;
    bool hasInverse = false;

    bool evaluate(f64 t, Vec3d& out) const {
        if (kind == Kind::Line) {
            out = lineP + lineD * t;
            return true;
        }
        if (kind == Kind::Conic) {
            out = f.world({rx * std::cos(t), ry * std::sin(t), 0.0});
            return true;
        }
        return bs.evaluate(t, 0.0, out);
    }

    f64 inverse(const Vec3d& p) const {
        if (kind == Kind::Line) {
            return dot(p - lineP, lineD) / dot(lineD, lineD);
        }
        const Vec3d q = f.local(p);
        return std::atan2(q.y / ry, q.x / rx);
    }
};

struct StepSurface {
    enum class Kind : u8 { Plane, Cylinder, Cone, Sphere, Torus, BSpline };
    Kind kind = Kind::Plane;
    std::string typeName;
    Placement f{};
    f64 R = 0.0;
    f64 minor = 0.0;
    f64 coneSin = 0.0, coneCos = 1.0;
    BSplineData bs{};
    f64 period = 0.0;
    f64 vPeriod = 0.0;
    bool planar = false;

    bool evaluate(f64 u, f64 v, Vec3d& out) const {
        switch (kind) {
        case Kind::Plane:
            out = f.world({u, v, 0.0});
            return true;
        case Kind::Cylinder:
            out = f.world({R * std::cos(u), R * std::sin(u), v});
            return true;
        case Kind::Cone:
            out = f.world({(R + v * coneSin) * std::cos(u), (R + v * coneSin) * std::sin(u), v * coneCos});
            return true;
        case Kind::Sphere:
            out = f.world({R * std::cos(v) * std::cos(u), R * std::cos(v) * std::sin(u), R * std::sin(v)});
            return true;
        case Kind::Torus:
            out = f.world({(R + minor * std::cos(v)) * std::cos(u),
                           (R + minor * std::cos(v)) * std::sin(u),
                           minor * std::sin(v)});
            return true;
        case Kind::BSpline:
            return bs.evaluate(u, v, out);
        }
        return false;
    }

    bool inverse(const Vec3d& p, f64 tolerance, Vec2d& outUv, std::string& err) const {
        switch (kind) {
        case Kind::Plane: {
            const Vec3d q = f.local(p);
            outUv = {q.x, q.y};
            return true;
        }
        case Kind::Cylinder: {
            const Vec3d q = f.local(p);
            outUv = {std::atan2(q.y, q.x), q.z};
            return true;
        }
        case Kind::Cone: {
            const Vec3d q = f.local(p);
            outUv = {std::atan2(q.y, q.x), q.z / coneCos};
            return true;
        }
        case Kind::Sphere: {
            const Vec3d q = f.local(p);
            outUv = {std::atan2(q.y, q.x), std::atan2(q.z, std::hypot(q.x, q.y))};
            return true;
        }
        case Kind::Torus: {
            const Vec3d q = f.local(p);
            outUv = {std::atan2(q.y, q.x), std::atan2(q.z, std::hypot(q.x, q.y) - R)};
            return true;
        }
        case Kind::BSpline: {
            Vec2d uv{0.0, 0.0};
            f64 bestErr = std::numeric_limits<f64>::infinity();
            for (int i = 0; i <= 12; ++i) {
                for (int j = 0; j <= 12; ++j) {
                    const f64 u = bs.uMin + (bs.uMax - bs.uMin) * (static_cast<f64>(i) / 12.0);
                    const f64 v = bs.vMin + (bs.vMax - bs.vMin) * (static_cast<f64>(j) / 12.0);
                    Vec3d q{};
                    if (!bs.evaluate(u, v, q)) { err = "STEP: invalid rational evaluation"; return false; }
                    const f64 d = length(p - q);
                    if (d < bestErr) { bestErr = d; uv = {u, v}; }
                }
            }
            const f64 du = (bs.uMax - bs.uMin) * 1e-5;
            const f64 dv = (bs.vMax - bs.vMin) * 1e-5;
            for (int k = 0; k < 30; ++k) {
                Vec3d P{}, PuP{}, PuM{}, PvP{}, PvM{};
                if (!bs.evaluate(uv.x, uv.y, P) ||
                    !bs.evaluate(uv.x + du, uv.y, PuP) || !bs.evaluate(uv.x - du, uv.y, PuM) ||
                    !bs.evaluate(uv.x, uv.y + dv, PvP) || !bs.evaluate(uv.x, uv.y - dv, PvM)) {
                    err = "STEP: invalid rational evaluation";
                    return false;
                }
                const Vec3d A = (PuP - PuM) * (1.0 / (2.0 * du));
                const Vec3d B = (PvP - PvM) * (1.0 / (2.0 * dv));
                const Vec3d D = P - p;
                const f64 aa = dot(A, A), ab = dot(A, B), bb = dot(B, B);
                const f64 det = aa * bb - ab * ab;
                if (det < 1e-24) break;
                const f64 nu = uv.x - (bb * dot(A, D) - ab * dot(B, D)) / det;
                const f64 nv = uv.y - (aa * dot(B, D) - ab * dot(A, D)) / det;
                uv.x = std::clamp(nu, bs.uMin, bs.uMax);
                uv.y = std::clamp(nv, bs.vMin, bs.vMax);
            }
            Vec3d finalP{};
            if (!bs.evaluate(uv.x, uv.y, finalP)) { err = "STEP: invalid rational evaluation"; return false; }
            if (length(finalP - p) > tolerance * 2.0) {
                err = "STEP: surface inversion failed";
                return false;
            }
            outUv = uv;
            return true;
        }
        }
        return false;
    }
};

struct EdgeCurveMeta {
    enum class Source : u8 { None, StepCurvePtr, SurfaceLine };
    Source source = Source::None;
    const StepCurve* curve = nullptr;
    const StepSurface* surf = nullptr;
    Vec2d uvA{};
    Vec2d uvB{};
    f64 a = 0.0;
    f64 b = 1.0;

    bool evaluate(f64 t, Vec3d& out) const {
        if (source == Source::StepCurvePtr) return curve->evaluate(t, out);
        if (source == Source::SurfaceLine) {
            const f64 u = uvA.x * (1.0 - t) + uvB.x * t;
            const f64 v = uvA.y * (1.0 - t) + uvB.y * t;
            return surf->evaluate(u, v, out);
        }
        return false;
    }
};

struct StepEvaluator {
    std::unordered_map<u64, StepEntity> entities;
    std::vector<u64> entityOrder;
    std::unordered_map<u64, std::shared_ptr<StepCurve>> curveCache;
    std::unordered_map<u64, std::shared_ptr<StepSurface>> surfaceCache;
    f64 scale = 1.0;
    f64 tolerance = 0.001;
    std::string error;

    bool fail(std::string_view msg) {
        if (error.empty()) {
            error = "STEP: ";
            error.append(msg);
        }
        return false;
    }

    const StepEntity* findEnt(u64 ref) const {
        const auto it = entities.find(ref);
        return it == entities.end() ? nullptr : &it->second;
    }

    const std::span<const StepVal>* getArgs(const StepVal& r, std::string_view type = {}) {
        if (r.kind != StepVal::Kind::Ref) { fail("missing entity #0"); return nullptr; }
        const StepEntity* e = findEnt(r.ref);
        if (!e) { fail("missing entity #" + std::to_string(r.ref)); return nullptr; }
        if (type.empty()) {
            if (e->components.empty()) { fail("missing entity #" + std::to_string(r.ref)); return nullptr; }
            return &e->components[0].args;
        }
        for (const auto& c : e->components) {
            if (c.type == type) return &c.args;
        }
        fail("expected " + std::string(type) + " at #" + std::to_string(r.ref));
        return nullptr;
    }

    bool hasComp(const StepVal& r, std::string_view type) const {
        if (r.kind != StepVal::Kind::Ref) return false;
        const StepEntity* e = findEnt(r.ref);
        if (!e) return false;
        for (const auto& c : e->components) if (c.type == type) return true;
        return false;
    }

    std::string_view kindOf(const StepVal& r) const {
        if (r.kind != StepVal::Kind::Ref) return {};
        const StepEntity* e = findEnt(r.ref);
        if (!e || e->components.empty()) return {};
        return e->components[0].type;
    }

    bool readTruth(const StepVal& v, bool& out) {
        if (v.kind != StepVal::Kind::Enum || (v.str != "T" && v.str != "F")) return fail("invalid boolean");
        out = (v.str == "T");
        return true;
    }

    bool readNum(const StepVal& v, f64& out) {
        if (v.kind != StepVal::Kind::Num || !std::isfinite(v.num)) return fail("invalid number");
        out = v.num;
        return true;
    }

    bool unitVec(const Vec3d& a, Vec3d& out) {
        if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z)) return fail("non-finite direction");
        const f64 m = std::max({std::abs(a.x), std::abs(a.y), std::abs(a.z)});
        if (!(m > 0.0)) return fail("zero direction");
        const Vec3d s = a * (1.0 / m);
        const f64 sn = length(s);
        if (!std::isfinite(sn) || !(sn > 0.0) || (m < 1e-14 && m * sn < 1e-14)) return fail("zero direction");
        out = s * (1.0 / sn);
        return true;
    }

    bool readPoint(const StepVal& r, Vec3d& out) {
        const auto* a = getArgs(r, "CARTESIAN_POINT");
        if (!a || a->size() < 2 || (*a)[1].kind != StepVal::Kind::List || (*a)[1].list.size() != 3) {
            return fail("expected 3D point");
        }
        return readNum((*a)[1].list[0], out.x) && readNum((*a)[1].list[1], out.y) && readNum((*a)[1].list[2], out.z);
    }

    bool readDirection(const StepVal& r, Vec3d& out) {
        const auto* a = getArgs(r, "DIRECTION");
        if (!a || a->size() < 2 || (*a)[1].kind != StepVal::Kind::List || (*a)[1].list.size() != 3) {
            return fail("expected 3D direction");
        }
        Vec3d v{};
        if (!readNum((*a)[1].list[0], v.x) || !readNum((*a)[1].list[1], v.y) || !readNum((*a)[1].list[2], v.z)) return false;
        return unitVec(v, out);
    }

    bool readPlacement(const StepVal& r, Placement& out) {
        const auto* a = getArgs(r, "AXIS2_PLACEMENT_3D");
        if (!a || a->size() < 2) return fail("expected AXIS2_PLACEMENT_3D");
        Vec3d z{0.0, 0.0, 1.0};
        if (a->size() > 2 && (*a)[2].kind != StepVal::Kind::Null) {
            if (!readDirection((*a)[2], z)) return false;
        }
        Vec3d raw{};
        if (a->size() > 3 && (*a)[3].kind != StepVal::Kind::Null) {
            if (!readDirection((*a)[3], raw)) return false;
        } else {
            raw = (std::abs(z.x) < 0.9) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
        }
        Vec3d x{};
        if (!unitVec(raw - z * dot(raw, z), x)) return false;
        const Vec3d y = cross(z, x);
        Vec3d origin{};
        if (!readPoint((*a)[1], origin)) return false;
        out = {origin, x, y, z};
        return true;
    }

    static bool prefixScale(std::string_view p, f64& out) {
        if (p == "EXA")   { out = 1e18; return true; }
        if (p == "PETA")  { out = 1e15; return true; }
        if (p == "TERA")  { out = 1e12; return true; }
        if (p == "GIGA")  { out = 1e9;  return true; }
        if (p == "MEGA")  { out = 1e6;  return true; }
        if (p == "KILO")  { out = 1e3;  return true; }
        if (p == "HECTO") { out = 100.0; return true; }
        if (p == "DECA")  { out = 10.0; return true; }
        if (p == "DECI")  { out = 0.1;  return true; }
        if (p == "CENTI") { out = 0.01; return true; }
        if (p == "MILLI") { out = 0.001; return true; }
        if (p == "MICRO") { out = 1e-6; return true; }
        if (p == "NANO")  { out = 1e-9; return true; }
        if (p == "PICO")  { out = 1e-12; return true; }
        return false;
    }

    bool unitScale(const StepVal& r, std::unordered_set<u64>& seen, f64& out) {
        if (r.kind != StepVal::Kind::Ref) return fail("unsupported length unit");
        if (!seen.insert(r.ref).second) return fail("cyclic units");
        if (hasComp(r, "SI_UNIT")) {
            const auto* a = getArgs(r, "SI_UNIT");
            if (!a || a->size() < 2 || (*a)[1].kind != StepVal::Kind::Enum || (*a)[1].str != "METRE") {
                return fail("unsupported length unit");
            }
            f64 p = 1.0;
            if ((*a)[0].kind != StepVal::Kind::Null) {
                if ((*a)[0].kind != StepVal::Kind::Enum || !prefixScale((*a)[0].str, p)) {
                    return fail("unknown unit prefix");
                }
            }
            out = 1000.0 * p;
            return true;
        }
        if (hasComp(r, "CONVERSION_BASED_UNIT")) {
            const auto* a = getArgs(r, "CONVERSION_BASED_UNIT");
            if (!a || a->size() < 2) return fail("unsupported length unit");
            const auto* m = hasComp((*a)[1], "MEASURE_WITH_UNIT")
                ? getArgs((*a)[1], "MEASURE_WITH_UNIT")
                : getArgs((*a)[1], "LENGTH_MEASURE_WITH_UNIT");
            if (!m || m->size() < 2) return fail("unsupported length unit");
            f64 factor = 0.0;
            if ((*m)[0].kind == StepVal::Kind::Num) {
                if (!readNum((*m)[0], factor)) return false;
            } else if ((*m)[0].kind == StepVal::Kind::Typed && !(*m)[0].list.empty()) {
                if (!readNum((*m)[0].list[0], factor)) return false;
            } else {
                return fail("invalid number");
            }
            f64 base = 0.0;
            if (!unitScale((*m)[1], seen, base)) return false;
            out = factor * base;
            return true;
        }
        return fail("unsupported length unit");
    }

    Vec3d mm(const Vec3d& p) const { return {p.x * scale, p.z * scale, -p.y * scale}; }
    Vec3d fromMm(const Vec3d& p) const { return {p.x / scale, -p.z / scale, p.y / scale}; }

    bool readBSpline(const StepVal& r, bool isSurface, BSplineData& out) {
        const std::string baseType = isSurface ? "B_SPLINE_SURFACE" : "B_SPLINE_CURVE";
        const std::string knotType = baseType + "_WITH_KNOTS";
        const std::string ratType = isSurface ? "RATIONAL_B_SPLINE_SURFACE" : "RATIONAL_B_SPLINE_CURVE";
        const bool simple = (kindOf(r) == knotType);
        const auto* base = simple ? getArgs(r) : getArgs(r, baseType);
        if (!base) return false;
        const size_t off = simple ? 1u : 0u;
        const size_t minArgs = isSurface ? (off + 3u) : (off + 2u);
        if (base->size() < minArgs) return fail("invalid spline knots");
        f64 pF = 0.0, qF = 0.0;
        if (!readNum((*base)[off], pF)) return false;
        if (isSurface && !readNum((*base)[off + 1u], qF)) return false;
        const int p = static_cast<int>(pF);
        const int q = isSurface ? static_cast<int>(qF) : 0;
        if (static_cast<f64>(p) != pF || p < 1 || p > 16) return fail("invalid spline knots");
        if (isSurface && (static_cast<f64>(q) != qF || q < 1 || q > 16)) return fail("invalid spline knots");

        const StepVal& refsVal = (*base)[off + (isSurface ? 2u : 1u)];
        if (refsVal.kind != StepVal::Kind::List || refsVal.list.empty()) return fail("invalid spline knots");

        out = BSplineData{};
        out.p = p;
        out.q = q;
        out.surface = isSurface;
        if (isSurface) {
            out.rows = static_cast<u32>(refsVal.list.size());
            if (refsVal.list[0].kind != StepVal::Kind::List || refsVal.list[0].list.empty()) return fail("invalid rational control net");
            out.cols = static_cast<u32>(refsVal.list[0].list.size());
            out.cp.reserve(static_cast<size_t>(out.rows) * out.cols);
            for (const auto& rowVal : refsVal.list) {
                if (rowVal.kind != StepVal::Kind::List || rowVal.list.size() != out.cols) return fail("invalid rational control net");
                for (const auto& ptRef : rowVal.list) {
                    Vec3d pt{};
                    if (!readPoint(ptRef, pt)) return false;
                    out.cp.push_back(pt);
                }
            }
        } else {
            out.rows = static_cast<u32>(refsVal.list.size());
            out.cols = 1u;
            out.cp.reserve(out.rows);
            for (const auto& ptRef : refsVal.list) {
                Vec3d pt{};
                if (!readPoint(ptRef, pt)) return false;
                out.cp.push_back(pt);
            }
        }

        if (hasComp(r, ratType)) {
            const auto* ra = getArgs(r, ratType);
            if (!ra || ra->empty() || (*ra)[0].kind != StepVal::Kind::List) return fail("invalid rational control net");
            const auto& wList = (*ra)[0].list;
            if (isSurface) {
                if (wList.size() != out.rows) return fail("invalid rational control net");
                out.weights.reserve(static_cast<size_t>(out.rows) * out.cols);
                for (const auto& rowW : wList) {
                    if (rowW.kind != StepVal::Kind::List || rowW.list.size() != out.cols) return fail("invalid rational control net");
                    for (const auto& wv : rowW.list) {
                        f64 w = 0.0;
                        if (!readNum(wv, w) || !(w > 0.0)) return fail("invalid rational control net");
                        out.weights.push_back(w);
                    }
                }
            } else {
                if (wList.size() != out.rows) return fail("invalid rational control net");
                out.weights.reserve(out.rows);
                for (const auto& wv : wList) {
                    f64 w = 0.0;
                    if (!readNum(wv, w) || !(w > 0.0)) return fail("invalid rational control net");
                    out.weights.push_back(w);
                }
            }
        }

        const auto* kFull = simple ? base : getArgs(r, knotType);
        if (!kFull) return false;
        const size_t kOff = simple ? (off + (isSurface ? 7u : 5u)) : 0u;
        const size_t kNeed = isSurface ? (kOff + 4u) : (kOff + 2u);
        if (kFull->size() < kNeed) return fail("invalid spline knots");

        auto expandKnots = [&](const StepVal& countsV, const StepVal& valsV, u32 count, int deg, std::vector<f64>& dst) -> bool {
            if (countsV.kind != StepVal::Kind::List || valsV.kind != StepVal::Kind::List ||
                countsV.list.size() != valsV.list.size()) return fail("invalid spline knots");
            dst.clear();
            f64 prev = 0.0;
            for (size_t i = 0; i < countsV.list.size(); ++i) {
                f64 nF = 0.0, v = 0.0;
                if (!readNum(countsV.list[i], nF) || !readNum(valsV.list[i], v)) return false;
                const int n = static_cast<int>(nF);
                if (static_cast<f64>(n) != nF || n < 1 || n > deg + 1 || (i > 0 && v <= prev)) {
                    return fail("invalid knot multiplicity");
                }
                prev = v;
                for (int j = 0; j < n; ++j) dst.push_back(v);
            }
            if (dst.size() != static_cast<size_t>(count) + static_cast<size_t>(deg) + 1u) {
                return fail("inconsistent spline knots");
            }
            return true;
        };

        if (!expandKnots((*kFull)[kOff], (*kFull)[kOff + (isSurface ? 2u : 1u)], out.rows, p, out.U)) return false;
        out.uMin = out.U[static_cast<size_t>(p)];
        out.uMax = out.U[static_cast<size_t>(out.rows)];
        if (isSurface) {
            if (!expandKnots((*kFull)[kOff + 1u], (*kFull)[kOff + 3u], out.cols, q, out.V)) return false;
            out.vMin = out.V[static_cast<size_t>(q)];
            out.vMax = out.V[static_cast<size_t>(out.cols)];
        }
        return true;
    }

    template <typename EvalFn>
    bool closestOnRange(EvalFn&& evalFn, f64 a, f64 b, const Vec3d& p, f64& outT) {
        f64 best = a;
        f64 bestErr = std::numeric_limits<f64>::infinity();
        const f64 span = (b - a) / 64.0;
        for (int i = 0; i <= 64; ++i) {
            const f64 t = a + static_cast<f64>(i) * span;
            Vec3d q{};
            if (!evalFn(t, q)) return fail("invalid rational evaluation");
            const f64 d = length(q - p);
            if (d < bestErr) { bestErr = d; best = t; }
        }
        f64 lo = std::max(a, best - span);
        f64 hi = std::min(b, best + span);
        for (int i = 0; i < 60; ++i) {
            const f64 x = lo + (hi - lo) / 3.0;
            const f64 y = hi - (hi - lo) / 3.0;
            Vec3d px{}, py{};
            if (!evalFn(x, px) || !evalFn(y, py)) return fail("invalid rational evaluation");
            if (length(px - p) < length(py - p)) hi = y;
            else lo = x;
        }
        outT = (lo + hi) * 0.5;
        return true;
    }

    bool closestOnCurve(const StepCurve& c, const Vec3d& p, f64& outT) {
        if (c.hasInverse) {
            outT = c.inverse(p);
            return true;
        }
        return closestOnRange([&](f64 t, Vec3d& q) { return c.evaluate(t, q); }, c.rangeA, c.rangeB, p, outT);
    }

    std::shared_ptr<StepCurve> getCurve(const StepVal& ref) {
        std::vector<const StepVal*> path;
        std::shared_ptr<StepCurve> base;
        const StepVal* value = &ref;
        for (;;) {
            if (value->kind != StepVal::Kind::Ref) { fail("missing entity #0"); return nullptr; }
            const auto [it, inserted] = curveCache.try_emplace(value->ref);
            if (!inserted) {
                if (!it->second) { fail("cyclic curve"); return nullptr; }
                base = it->second;
                break;
            }
            path.push_back(value);
            const auto type = kindOf(*value);
            if (type != "SURFACE_CURVE" && type != "SEAM_CURVE" && type != "TRIMMED_CURVE") break;
            const auto* args = getArgs(*value);
            if (!args || args->size() < 2) { fail("invalid curve reference"); return nullptr; }
            value = &(*args)[1];
        }
        for (auto i = path.rbegin(); i != path.rend(); ++i) {
            base = readCurve(**i, base);
            if (!base) return nullptr;
            curveCache[(*i)->ref] = base;
        }
        return base;
    }

    std::shared_ptr<StepCurve> readCurve(const StepVal& r, const std::shared_ptr<StepCurve>& base) {
        const std::string_view type = kindOf(r);
        const auto* a = getArgs(r);
        if (!a) return nullptr;
        std::shared_ptr<StepCurve> c;
        if (type == "SURFACE_CURVE" || type == "SEAM_CURVE") {
            return base;
        } else if (type == "LINE") {
            if (a->size() < 3) { fail("invalid LINE"); return nullptr; }
            c = std::make_shared<StepCurve>();
            c->kind = StepCurve::Kind::Line;
            if (!readPoint((*a)[1], c->lineP)) return nullptr;
            const auto* v = getArgs((*a)[2], "VECTOR");
            if (!v || v->size() < 3) { fail("invalid VECTOR"); return nullptr; }
            Vec3d dir{};
            f64 mag = 0.0;
            if (!readDirection((*v)[1], dir) || !readNum((*v)[2], mag)) return nullptr;
            c->lineD = dir * mag;
            c->rangeA = -1.0;
            c->rangeB = 1.0;
            c->hasInverse = true;
        } else if (type == "CIRCLE" || type == "ELLIPSE") {
            if (a->size() < (type == "CIRCLE" ? 3u : 4u)) { fail("invalid conic"); return nullptr; }
            c = std::make_shared<StepCurve>();
            c->kind = StepCurve::Kind::Conic;
            if (!readPlacement((*a)[1], c->f) || !readNum((*a)[2], c->rx)) return nullptr;
            if (type == "CIRCLE") c->ry = c->rx;
            else if (!readNum((*a)[3], c->ry)) return nullptr;
            if (!(c->rx > 0.0 && c->ry > 0.0)) { fail("invalid conic radius"); return nullptr; }
            c->rangeA = 0.0;
            c->rangeB = 2.0 * kPi;
            c->period = 2.0 * kPi;
            c->hasInverse = true;
        } else if (hasComp(r, "B_SPLINE_CURVE") || type == "B_SPLINE_CURVE_WITH_KNOTS") {
            c = std::make_shared<StepCurve>();
            c->kind = StepCurve::Kind::BSpline;
            if (!readBSpline(r, false, c->bs)) return nullptr;
            c->rangeA = c->bs.uMin;
            c->rangeB = c->bs.uMax;
            c->hasInverse = false;
        } else if (type == "TRIMMED_CURVE") {
            if (a->size() < 4) { fail("invalid TRIMMED_CURVE"); return nullptr; }
            c = std::make_shared<StepCurve>(*base);
            auto readParam = [&](const StepVal& listV, f64& out) -> bool {
                if (listV.kind != StepVal::Kind::List) return fail("invalid TRIMMED_CURVE trim");
                for (const auto& v : listV.list) {
                    if (v.kind == StepVal::Kind::Typed && v.str == "PARAMETER_VALUE" && !v.list.empty()) {
                        return readNum(v.list[0], out);
                    }
                }
                for (const auto& v : listV.list) {
                    if (v.kind == StepVal::Kind::Ref) {
                        Vec3d pt{};
                        if (!readPoint(v, pt)) return false;
                        return closestOnCurve(*c, pt, out);
                    }
                }
                return fail("invalid TRIMMED_CURVE trim");
            };
            if (!readParam((*a)[2], c->rangeA) || !readParam((*a)[3], c->rangeB)) return nullptr;
        } else {
            fail("unsupported curve " + std::string(type) + " #" + std::to_string(r.ref));
            return nullptr;
        }
        return c;
    }

    std::shared_ptr<StepSurface> getSurface(const StepVal& r) {
        if (r.kind != StepVal::Kind::Ref) { fail("missing entity #0"); return nullptr; }
        if (auto it = surfaceCache.find(r.ref); it != surfaceCache.end()) return it->second;
        const std::string_view type = kindOf(r);
        const auto* a = getArgs(r);
        if (!a) return nullptr;
        auto s = std::make_shared<StepSurface>();
        s->typeName = std::string(type);
        if (hasComp(r, "B_SPLINE_SURFACE") || type == "B_SPLINE_SURFACE_WITH_KNOTS") {
            s->kind = StepSurface::Kind::BSpline;
            if (!readBSpline(r, true, s->bs)) return nullptr;
        } else {
            if (a->size() < 2 || !readPlacement((*a)[1], s->f)) return nullptr;
            if (type == "PLANE") {
                s->kind = StepSurface::Kind::Plane;
                s->planar = true;
            } else if (type == "CYLINDRICAL_SURFACE") {
                if (a->size() < 3 || !readNum((*a)[2], s->R)) return nullptr;
                s->kind = StepSurface::Kind::Cylinder;
                s->period = 2.0 * kPi;
            } else if (type == "CONICAL_SURFACE") {
                f64 angle = 0.0;
                if (a->size() < 4 || !readNum((*a)[2], s->R) || !readNum((*a)[3], angle)) return nullptr;
                s->kind = StepSurface::Kind::Cone;
                s->coneSin = std::sin(angle);
                s->coneCos = std::cos(angle);
                s->period = 2.0 * kPi;
            } else if (type == "SPHERICAL_SURFACE") {
                if (a->size() < 3 || !readNum((*a)[2], s->R)) return nullptr;
                s->kind = StepSurface::Kind::Sphere;
                s->period = 2.0 * kPi;
            } else if (type == "TOROIDAL_SURFACE") {
                if (a->size() < 4 || !readNum((*a)[2], s->R) || !readNum((*a)[3], s->minor)) return nullptr;
                s->kind = StepSurface::Kind::Torus;
                s->period = 2.0 * kPi;
                s->vPeriod = 2.0 * kPi;
            } else {
                fail("unsupported surface " + std::string(type) + " #" + std::to_string(r.ref));
                return nullptr;
            }
        }
        surfaceCache[r.ref] = s;
        return s;
    }
};

struct I64TripleHash {
    size_t operator()(const std::array<i64, 3>& k) const noexcept {
        u64 h = static_cast<u64>(k[0]) * 11400714819323198485ull;
        h ^= static_cast<u64>(k[1]) * 14029467366897019727ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(k[2]) * 1609587929392839161ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

struct U64PairHash {
    size_t operator()(const std::pair<u32, u32>& k) const noexcept {
        return static_cast<size_t>((static_cast<u64>(k.first) << 32) ^ static_cast<u64>(k.second));
    }
};

inline Vec3d evalBezier(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 u = 1.0 - t;
    const f64 u2 = u * u, t2 = t * t;
    return cp[0] * (u2 * u) + cp[1] * (3.0 * u2 * t) + cp[2] * (3.0 * u * t2) + cp[3] * (t2 * t);
}

inline f64 triangleDistance(const Vec3d& P, const Vec3d& a, const Vec3d& b, const Vec3d& c) {
    const Vec3d u = b - a, v = c - a, w = P - a;
    const f64 uu = dot(u, u), vv = dot(v, v), uv = dot(u, v);
    const f64 wu = dot(w, u), wv = dot(w, v);
    const f64 den = uu * vv - uv * uv;
    if (den > 1e-30) {
        const f64 x = (wu * vv - wv * uv) / den;
        const f64 y = (wv * uu - wu * uv) / den;
        if (x >= 0.0 && y >= 0.0 && x + y <= 1.0) {
            const Vec3d n = cross(u, v);
            return std::abs(dot(w, n)) / length(n);
        }
    }
    auto edgeDist = [&](const Vec3d& e0, const Vec3d& e1) {
        const Vec3d d = e1 - e0;
        const f64 dd = dot(d, d);
        const f64 t = std::clamp(dot(P - e0, d) / (dd != 0.0 ? dd : 1.0), 0.0, 1.0);
        return length(P - (e0 + d * t));
    };
    return std::min({edgeDist(a, b), edgeDist(b, c), edgeDist(c, a)});
}

struct RawEdgeRef {
    u32 edge = 0;
    bool reversed = false;
};

std::vector<RawEdgeRef> reverseLoop(const std::vector<RawEdgeRef>& loop) {
    std::vector<RawEdgeRef> out;
    out.reserve(loop.size());
    for (size_t i = loop.size(); i > 0; --i) {
        out.push_back({loop[i - 1].edge, !loop[i - 1].reversed});
    }
    return out;
}

} // namespace

bool parseStepWeb(std::span<const u8> bytes,
                  ParsedStepScene& out,
                  std::string* outError,
                  const StepDecodeOptions& options) {
    out = ParsedStepScene{};
    if (outError) outError->clear();

    StepCtx ctx{};
    ctx.text = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    if (!ctx.take("ISO-10303-21;") || !ctx.take("HEADER;")) {
        if (outError) *outError = ctx.error;
        return false;
    }
    bool schema = false;
    for (;;) {
        if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        if (ctx.startsWith("ENDSEC")) break;
        std::string type;
        StepVal args{};
        if (!ctx.parseWord(type) || !ctx.parseValue(args) || !ctx.take(";")) {
            if (outError) *outError = ctx.error;
            return false;
        }
        if (type == "FILE_SCHEMA") schema = true;
    }
    if (!ctx.take("ENDSEC;")) { if (outError) *outError = ctx.error; return false; }
    if (!schema) { if (outError) *outError = "STEP: missing schema"; return false; }
    if (!ctx.take("DATA;")) { if (outError) *outError = ctx.error; return false; }

    ctx.lists.clear();
    ctx.refs.clear();
    StepEvaluator ev{};
    ExpansionBudget expansion;
    for (;;) {
        if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        if (ctx.startsWith("ENDSEC")) break;
        StepVal idVal{};
        if (!ctx.parseValue(idVal)) { if (outError) *outError = ctx.error; return false; }
        if (idVal.kind != StepVal::Kind::Ref || ev.entities.contains(idVal.ref)) {
            if (outError) *outError = "STEP: invalid or duplicate entity";
            return false;
        }
        if (!ctx.take("=") || !ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        StepEntity ent{};
        ent.id = idVal.ref;
        if (ctx.at < ctx.text.size() && ctx.text[ctx.at] == '(') {
            ++ctx.at;
            for (;;) {
                if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
                if (ctx.at < ctx.text.size() && ctx.text[ctx.at] == ')') { ++ctx.at; break; }
                StepComp comp{};
                StepVal argsVal{};
                if (!ctx.parseWord(comp.type) || !ctx.parseValue(argsVal)) {
                    if (outError) *outError = ctx.error;
                    return false;
                }
                if (argsVal.kind != StepVal::Kind::List) {
                    if (outError) *outError = "STEP: expected entity arguments";
                    return false;
                }
                comp.args = argsVal.list;
                ent.components.push_back(std::move(comp));
            }
        } else {
            StepComp comp{};
            StepVal argsVal{};
            if (!ctx.parseWord(comp.type) || !ctx.parseValue(argsVal)) {
                if (outError) *outError = ctx.error;
                return false;
            }
            if (argsVal.kind != StepVal::Kind::List) {
                if (outError) *outError = "STEP: expected entity arguments";
                return false;
            }
            comp.args = argsVal.list;
            ent.components.push_back(std::move(comp));
        }
        if (!ctx.take(";")) { if (outError) *outError = ctx.error; return false; }
        ev.entityOrder.push_back(idVal.ref);
        ev.entities.emplace(idVal.ref, std::move(ent));
    }
    if (!ctx.take("ENDSEC;") || !ctx.take("END-ISO-10303-21;") || !ctx.skipSpace()) {
        if (outError) *outError = ctx.error;
        return false;
    }
    if (ctx.at != ctx.text.size()) {
        if (outError) *outError = "STEP: trailing data";
        return false;
    }

    for (u64 ref : ctx.refs) {
        if (!ev.entities.contains(ref)) {
            if (outError) *outError = "STEP: missing entity #" + std::to_string(ref);
            return false;
        }
    }
    std::vector<u64>().swap(ctx.refs);

    // Length units
    std::vector<f64> scales;
    for (u64 id : ev.entityOrder) {
        const auto& ent = ev.entities.at(id);
        for (const auto& c : ent.components) {
            if (c.type != "GLOBAL_UNIT_ASSIGNED_CONTEXT") continue;
            if (c.args.empty() || c.args[0].kind != StepVal::Kind::List) {
                if (outError) *outError = "STEP: ambiguous length units";
                return false;
            }
            std::vector<StepVal> lengths;
            for (const auto& uRef : c.args[0].list) {
                if (ev.hasComp(uRef, "LENGTH_UNIT")) lengths.push_back(uRef);
            }
            if (lengths.size() != 1u) {
                if (outError) *outError = "STEP: ambiguous length units";
                return false;
            }
            std::unordered_set<u64> seen;
            f64 sc = 0.0;
            if (!ev.unitScale(lengths[0], seen, sc)) {
                if (outError) *outError = ev.error;
                return false;
            }
            scales.push_back(sc);
        }
    }
    if (scales.empty()) {
        if (outError) *outError = "STEP: missing length units";
        return false;
    }
    for (size_t i = 1; i < scales.size(); ++i) {
        if (scales[i] != scales[0]) {
            if (outError) *outError = "STEP: mixed representation units need explicit conversion";
            return false;
        }
    }
    ev.scale = scales[0];
    ev.tolerance = 0.001 / ev.scale;

    if (options.rejectAssemblies) {
        for (u64 id : ev.entityOrder) {
            const auto& ent = ev.entities.at(id);
            for (const auto& c : ent.components) {
                if (c.type == "MAPPED_ITEM") {
                    if (outError) *outError = "STEP: mapped assemblies are not supported yet";
                    return false;
                }
                if (c.type == "ITEM_DEFINED_TRANSFORMATION") {
                    if (c.args.size() < 4) {
                        if (outError) *outError = "STEP: transformed assemblies are not supported yet";
                        return false;
                    }
                    Placement pa{}, pb{};
                    if (!ev.readPlacement(c.args[2], pa) || !ev.readPlacement(c.args[3], pb)) {
                        if (outError) *outError = ev.error;
                        return false;
                    }
                    if (length(pa.origin - pb.origin) > ev.tolerance ||
                        length(pa.x - pb.x) > 1e-10 || length(pa.y - pb.y) > 1e-10 || length(pa.z - pb.z) > 1e-10) {
                        if (outError) *outError = "STEP: transformed assemblies are not supported yet";
                        return false;
                    }
                }
            }
        }
    }

    // Collect solid / shell roots in file order
    std::vector<u64> solids;
    for (u64 id : ev.entityOrder) {
        const auto& ent = ev.entities.at(id);
        for (const auto& c : ent.components) {
            if (c.type == "MANIFOLD_SOLID_BREP" || c.type == "BREP_WITH_VOIDS" ||
                c.type == "SHELL_BASED_SURFACE_MODEL" || c.type == "FACE_BASED_SURFACE_MODEL") {
                solids.push_back(id);
                break;
            }
        }
    }
    if (solids.empty()) {
        if (outError) *outError = "STEP: no supported B-rep solids or surface shells";
        return false;
    }

    std::string lastSolidError;
    for (u64 solidId : solids) {
        ev.error.clear();
        auto buildSolid = [&]() -> bool {
            StepVal solidRef{};
            solidRef.kind = StepVal::Kind::Ref;
            solidRef.ref = solidId;
            const std::string_view solidType = ev.kindOf(solidRef);
            const auto* a = ev.getArgs(solidRef);
            if (!a || a->size() < 2) return ev.fail("invalid solid");

            std::vector<StepVal> shells;
            if (solidType == "BREP_WITH_VOIDS") {
                shells.push_back((*a)[1]);
                if (a->size() >= 3 && (*a)[2].kind == StepVal::Kind::List) {
                    for (const auto& voidRef : (*a)[2].list) {
                        const auto* ocs = ev.getArgs(voidRef, "ORIENTED_CLOSED_SHELL");
                        if (!ocs || ocs->size() < 4) return ev.fail("invalid ORIENTED_CLOSED_SHELL");
                        shells.push_back((*ocs)[3]);
                    }
                }
            } else if ((*a)[1].kind == StepVal::Kind::List) {
                shells.assign((*a)[1].list.begin(), (*a)[1].list.end());
            } else {
                shells.push_back((*a)[1]);
            }

            std::vector<StepVal> faces;
            for (const auto& sh : shells) {
                const auto* sa = ev.getArgs(sh);
                if (!sa || sa->size() < 2 || (*sa)[1].kind != StepVal::Kind::List) return ev.fail("invalid shell");
                for (const auto& fRef : (*sa)[1].list) faces.push_back(fRef);
            }

            // Per-solid dynamic cage builder (mirrors JS vertices/segments/sequences)
            u32 nextId = 1u;
            std::vector<Vec3d> vPos;
            std::vector<std::string> vIdStr;
            std::unordered_map<std::array<i64, 3>, std::vector<u32>, I64TripleHash> vGrid;
            bool hasVOrigin = false;
            Vec3d vOrigin{};

            struct SegRec {
                std::string id;
                u32 a = 0, b = 0;
                Vec3d ha{}, hb{};
                std::string seqId;
                EdgeCurveMeta meta{};
            };
            std::vector<SegRec> segs;
            std::unordered_map<std::pair<u32, u32>, std::vector<u32>, U64PairHash> edgeBuckets;

            auto addVertex = [&](const Vec3d& pRaw, u32& outIdx) -> bool {
                const Vec3d P = ev.mm(pRaw);
                if (!std::isfinite(P.x) || !std::isfinite(P.y) || !std::isfinite(P.z)) {
                    return ev.fail("non-finite vertex");
                }
                if (!hasVOrigin) {
                    hasVOrigin = true;
                    vOrigin = P;
                }
                const Vec3d rel = P - vOrigin;
                auto quantCoord = [](f64 v) -> i64 {
                    const f64 q = v / 1e-7;
                    if (!std::isfinite(q)) return 0;
                    return static_cast<i64>(std::llround(std::clamp(q, -4.0e18, 4.0e18)));
                };
                const std::array<i64, 3> key{quantCoord(rel.x), quantCoord(rel.y), quantCoord(rel.z)};
                auto& bucket = vGrid[key];
                for (u32 cand : bucket) {
                    if (length(vPos[cand] - P) <= 2e-7) {
                        outIdx = cand;
                        return true;
                    }
                }
                const u32 idx = static_cast<u32>(vPos.size());
                vPos.push_back(P);
                vIdStr.push_back("v" + std::to_string(nextId++));
                bucket.push_back(idx);
                outIdx = idx;
                return true;
            };

            auto addSegment = [&](const std::array<Vec3d, 4>& cpRaw, const EdgeCurveMeta& meta, RawEdgeRef& outRef) -> bool {
                u32 aIdx = 0, bIdx = 0;
                if (!addVertex(cpRaw[0], aIdx) || !addVertex(cpRaw[3], bIdx)) return false;
                if (aIdx == bIdx) return ev.fail("degenerate patch edge");
                const std::array<Vec3d, 4> C{ev.mm(cpRaw[0]), ev.mm(cpRaw[1]), ev.mm(cpRaw[2]), ev.mm(cpRaw[3])};
                const auto pairKey = std::make_pair(std::min(aIdx, bIdx), std::max(aIdx, bIdx));
                auto& list = edgeBuckets[pairKey];
                for (u32 sid : list) {
                    const auto& s = segs[sid];
                    std::array<Vec3d, 4> P{vPos[s.a], vPos[s.a] + s.ha, vPos[s.b] + s.hb, vPos[s.b]};
                    if (s.a != aIdx) std::reverse(P.begin(), P.end());
                    bool match = true;
                    for (int k = 0; k < 4; ++k) {
                        if (length(P[static_cast<size_t>(k)] - C[static_cast<size_t>(k)]) >= 1e-5) { match = false; break; }
                    }
                    if (match) {
                        outRef = {sid, s.a != aIdx};
                        return true;
                    }
                }
                const u32 sid = static_cast<u32>(segs.size());
                SegRec rec{};
                rec.id = "s" + std::to_string(nextId++);
                rec.seqId = "q" + std::to_string(nextId++);
                rec.a = aIdx;
                rec.b = bIdx;
                rec.ha = C[1] - C[0];
                rec.hb = C[2] - C[3];
                rec.meta = meta;
                segs.push_back(std::move(rec));
                list.push_back(sid);
                outRef = {sid, false};
                return true;
            };

            auto fitCubic = [&](auto&& evalFn, f64 ta, f64 tb, std::array<Vec3d, 4>& outCp) -> bool {
                Vec3d P{}, Q{}, A{}, B{};
                if (!evalFn(ta, P) || !evalFn(tb, Q) ||
                    !evalFn(ta + (tb - ta) / 3.0, A) || !evalFn(ta + 2.0 * (tb - ta) / 3.0, B)) {
                    return ev.fail("invalid rational evaluation");
                }
                const Vec3d dQ = Q - P, dA = A - P, dB = B - P;
                const Vec3d D = dA * 27.0 - dQ;
                const Vec3d E = dB * 27.0 - dQ * 8.0;
                outCp = {P, P + (D * 2.0 - E) * (1.0 / 18.0), P + (E * 2.0 - D) * (1.0 / 18.0), Q};
                return true;
            };

            struct FittedPiece { RawEdgeRef ref; };
            auto coordRoundoffTol = [](f64 baseTol, f64 maxAbsCoord) -> f64 {
                return std::max(baseTol, maxAbsCoord * 16.0 * std::numeric_limits<f64>::epsilon());
            };
            auto fitPiece = [&](auto&& evalFn, const EdgeCurveMeta& baseMeta, f64 ta, f64 tb,
                                std::vector<FittedPiece>& pieces, bool& split) -> bool {
                std::array<Vec3d, 4> cp{};
                if (!fitCubic(evalFn, ta, tb, cp)) return false;
                static constexpr f64 kTests[5] = {0.125, 0.25, 0.5, 0.75, 0.875};
                const std::array<Vec3d, 4> cpOff{Vec3d{0.0, 0.0, 0.0}, cp[1] - cp[0], cp[2] - cp[0], cp[3] - cp[0]};
                f64 maxErr = 0.0;
                f64 maxAbs = 0.0;
                for (const Vec3d& q : cp) {
                    maxAbs = std::max({maxAbs, std::abs(q.x), std::abs(q.y), std::abs(q.z)});
                }
                for (f64 t : kTests) {
                    Vec3d target{};
                    if (!evalFn(ta + (tb - ta) * t, target)) return ev.fail("invalid rational evaluation");
                    maxAbs = std::max({maxAbs, std::abs(target.x), std::abs(target.y), std::abs(target.z)});
                    maxErr = std::max(maxErr, length(evalBezier(cpOff, t) - (target - cp[0])));
                }
                if (maxErr > coordRoundoffTol(ev.tolerance * 0.1, maxAbs) || length(cp[0] - cp[3]) < ev.tolerance * 0.01) {
                    split = true;
                    return true;
                }
                EdgeCurveMeta pieceMeta = baseMeta;
                pieceMeta.a = ta;
                pieceMeta.b = tb;
                RawEdgeRef ref{};
                if (!addSegment(cp, pieceMeta, ref)) return false;
                pieces.push_back({ref});
                return true;
            };

            std::unordered_map<u64, std::vector<FittedPiece>> sourceEdges;
            auto getEdgePieces = [&](const StepVal& r) -> const std::vector<FittedPiece>* {
                if (r.kind != StepVal::Kind::Ref) { ev.fail("missing entity #0"); return nullptr; }
                if (auto it = sourceEdges.find(r.ref); it != sourceEdges.end()) return &it->second;
                const auto* e = ev.getArgs(r, "EDGE_CURVE");
                if (!e || e->size() < 5) { ev.fail("invalid EDGE_CURVE"); return nullptr; }
                const auto* vp1 = ev.getArgs((*e)[1], "VERTEX_POINT");
                const auto* vp2 = ev.getArgs((*e)[2], "VERTEX_POINT");
                if (!vp1 || vp1->size() < 2 || !vp2 || vp2->size() < 2) { ev.fail("invalid VERTEX_POINT"); return nullptr; }
                Vec3d P{}, Q{};
                if (!ev.readPoint((*vp1)[1], P) || !ev.readPoint((*vp2)[1], Q)) return nullptr;
                auto c = ev.getCurve((*e)[3]);
                if (!c) return nullptr;
                bool forward = true;
                if (!ev.readTruth((*e)[4], forward)) return nullptr;
                f64 ta = 0.0, tb = 0.0;
                if (!ev.closestOnCurve(*c, P, ta) || !ev.closestOnCurve(*c, Q, tb)) return nullptr;
                if (c->period > 0.0) {
                    if (forward) {
                        while (tb <= ta + 1e-10) tb += c->period;
                    } else {
                        while (tb >= ta - 1e-10) tb -= c->period;
                    }
                }
                Vec3d evalA{}, evalB{};
                if (!c->evaluate(ta, evalA) || !c->evaluate(tb, evalB)) { ev.fail("invalid rational evaluation"); return nullptr; }
                const f64 maxEndA = std::max({std::abs(evalA.x), std::abs(evalA.y), std::abs(evalA.z), std::abs(P.x), std::abs(P.y), std::abs(P.z)});
                const f64 maxEndB = std::max({std::abs(evalB.x), std::abs(evalB.y), std::abs(evalB.z), std::abs(Q.x), std::abs(Q.y), std::abs(Q.z)});
                if (length(evalA - P) > coordRoundoffTol(ev.tolerance, maxEndA) ||
                    length(evalB - Q) > coordRoundoffTol(ev.tolerance, maxEndB)) {
                    ev.fail("edge endpoints disagree with curve #" + std::to_string(r.ref));
                    return nullptr;
                }
                EdgeCurveMeta meta{};
                meta.source = EdgeCurveMeta::Source::StepCurvePtr;
                meta.curve = c.get();
                std::vector<FittedPiece> pieces;
                auto eval = [&](f64 t, Vec3d& outP) { return c->evaluate(t, outP); };
                if (!fitIntervals(ta, tb, expansion, sizeof(SplineSegment) + sizeof(FittedPiece) + sizeof(EdgeCurveMeta),
                    [&](f64 a, f64 b, bool& split) { return fitPiece(eval, meta, a, b, pieces, split); })) {
                    if (ev.error.empty()) ev.fail("curve approximation did not converge");
                    return nullptr;
                }
                auto [ins, _] = sourceEdges.emplace(r.ref, std::move(pieces));
                return &ins->second;
            };

            struct FaceRec {
                u64 id = 0;
                std::shared_ptr<StepSurface> s;
                std::vector<std::vector<RawEdgeRef>> loops;
                bool forward = true;
            };
            std::vector<FaceRec> faceList;
            faceList.reserve(faces.size());

            for (const auto& r : faces) {
                const auto* f = ev.getArgs(r, "ADVANCED_FACE");
                if (!f || f->size() < 4 || (*f)[1].kind != StepVal::Kind::List) return ev.fail("invalid ADVANCED_FACE");
                auto s = ev.getSurface((*f)[2]);
                if (!s) return false;
                bool faceFwd = true;
                if (!ev.readTruth((*f)[3], faceFwd)) return false;

                struct BoundRec {
                    std::vector<RawEdgeRef> refs;
                    bool outer = false;
                    f64 area = 0.0;
                };
                std::vector<BoundRec> bounds;
                bounds.reserve((*f)[1].list.size());
                for (const auto& bVal : (*f)[1].list) {
                    const auto* ba = ev.getArgs(bVal);
                    if (!ba || ba->size() < 3) return ev.fail("invalid face bound");
                    const auto* loopArgs = ev.getArgs((*ba)[1], "EDGE_LOOP");
                    if (!loopArgs || loopArgs->size() < 2 || (*loopArgs)[1].kind != StepVal::Kind::List) return ev.fail("invalid EDGE_LOOP");
                    bool boundOrient = true;
                    if (!ev.readTruth((*ba)[2], boundOrient)) return false;

                    std::vector<RawEdgeRef> refs;
                    for (const auto& oriented : (*loopArgs)[1].list) {
                        const auto* oe = ev.getArgs(oriented, "ORIENTED_EDGE");
                        if (!oe || oe->size() < 5) return ev.fail("invalid ORIENTED_EDGE");
                        const auto* pieces = getEdgePieces((*oe)[3]);
                        if (!pieces) return false;
                        bool edgeOrient = true;
                        if (!ev.readTruth((*oe)[4], edgeOrient)) return false;
                        std::vector<RawEdgeRef> pRefs;
                        pRefs.reserve(pieces->size());
                        for (const auto& p : *pieces) pRefs.push_back(p.ref);
                        if (!edgeOrient) pRefs = reverseLoop(pRefs);
                        refs.insert(refs.end(), pRefs.begin(), pRefs.end());
                    }
                    if (!boundOrient) refs = reverseLoop(refs);

                    BoundRec br{};
                    br.outer = ev.hasComp(bVal, "FACE_OUTER_BOUND");
                    br.refs = std::move(refs);
                    if (s->planar) {
                        Vec3d sum{0.0, 0.0, 0.0};
                        bool hasOrigin = false;
                        Vec3d origin{};
                        for (const auto& ref : br.refs) {
                            const auto& seg = segs[ref.edge];
                            std::array<Vec3d, 4> cp{vPos[seg.a], vPos[seg.a] + seg.ha, vPos[seg.b] + seg.hb, vPos[seg.b]};
                            if (ref.reversed) std::reverse(cp.begin(), cp.end());
                            if (!hasOrigin) { origin = cp[0]; hasOrigin = true; }
                            Vec3d prev = cp[0];
                            for (int i = 1; i <= 8; ++i) {
                                const Vec3d cur = evalBezier(cp, static_cast<f64>(i) / 8.0);
                                sum = sum + cross(prev - origin, cur - origin);
                                prev = cur;
                            }
                        }
                        br.area = length(sum);
                    }
                    bounds.push_back(std::move(br));
                }

                std::stable_sort(bounds.begin(), bounds.end(), [&](const BoundRec& ba, const BoundRec& bb) {
                    if (ba.outer != bb.outer) return ba.outer > bb.outer;
                    if (s->planar) return ba.area > bb.area;
                    return false;
                });

                FaceRec fr{};
                fr.id = r.ref;
                fr.s = std::move(s);
                fr.forward = faceFwd;
                fr.loops.reserve(bounds.size());
                for (auto& b : bounds) {
                    for (size_t i = 0; i < b.refs.size(); ++i) {
                        const auto& ra = b.refs[i];
                        const auto& rb = b.refs[(i + 1u) % b.refs.size()];
                        const u32 endA = ra.reversed ? segs[ra.edge].a : segs[ra.edge].b;
                        const u32 startB = rb.reversed ? segs[rb.edge].b : segs[rb.edge].a;
                        if (endA != startB) return ev.fail("disconnected face boundary #" + std::to_string(r.ref));
                    }
                    fr.loops.push_back(std::move(b.refs));
                }
                faceList.push_back(std::move(fr));
            }

            struct CellRec {
                std::vector<std::vector<RawEdgeRef>> loops;
                std::shared_ptr<StepSurface> surf;
                bool hasDomain = false;
                std::array<f64, 4> domain{}; // u0, u1, v0, v1
            };
            std::vector<CellRec> cells;

            for (const auto& face : faceList) {
                const auto& s = face.s;
                if (s->planar) {
                    cells.push_back({face.loops, s, false, {}});
                    continue;
                }
                std::vector<std::vector<Vec2d>> samples(face.loops.size());
                for (size_t li = 0; li < face.loops.size(); ++li) {
                    samples[li].reserve(face.loops[li].size());
                    for (const auto& ref : face.loops[li]) {
                        const auto& seg = segs[ref.edge];
                        const Vec3d& P = vPos[ref.reversed ? seg.b : seg.a];
                        Vec2d uv{};
                        if (!s->inverse(ev.fromMm(P), ev.tolerance, uv, ev.error)) return false;
                        samples[li].push_back(uv);
                    }
                }
                auto unwrap = [&](int axis, f64 period) {
                    if (period <= 0.0) return;
                    for (auto& list : samples) {
                        for (size_t i = 1; i < list.size(); ++i) {
                            f64& cur = axis == 0 ? list[i].x : list[i].y;
                            const f64 prev = axis == 0 ? list[i - 1].x : list[i - 1].y;
                            while (cur - prev > period * 0.5) cur -= period;
                            while (cur - prev < -period * 0.5) cur += period;
                        }
                    }
                };
                unwrap(0, s->period);
                unwrap(1, s->vPeriod);

                std::vector<Vec2d> all;
                f64 u0 = std::numeric_limits<f64>::infinity(), u1 = -std::numeric_limits<f64>::infinity();
                f64 v0 = std::numeric_limits<f64>::infinity(), v1 = -std::numeric_limits<f64>::infinity();
                for (const auto& list : samples) {
                    for (const auto& p : list) {
                        all.push_back(p);
                        u0 = std::min(u0, p.x); u1 = std::max(u1, p.x);
                        v0 = std::min(v0, p.y); v1 = std::max(v1, p.y);
                    }
                }
                constexpr f64 eps = 1e-5;
                auto constVLoops = [&]() {
                    for (const auto& l : samples) {
                        if (l.empty()) return false;
                        f64 lo = l[0].y, hi = l[0].y;
                        for (const auto& p : l) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
                        if (hi - lo >= eps) return false;
                    }
                    return true;
                };
                if (s->period > 0.0 && face.loops.size() == 2u && constVLoops()) {
                    u0 = 0.0;
                    u1 = s->period;
                    for (auto& p : all) {
                        p.x = std::fmod(std::fmod(p.x, s->period) + s->period, s->period);
                    }
                } else if (face.loops.size() != 1u) {
                    return ev.fail("non-rectangular trimmed " + s->typeName + " face #" + std::to_string(face.id));
                }
                if (!(u1 - u0 > 1e-10 && v1 - v0 > 1e-10)) {
                    return ev.fail("singular surface trim #" + std::to_string(face.id));
                }

                auto near = [&](f64 x, f64 y) { return std::abs(x - y) < eps; };
                auto normalize = [&](Vec2d& p) {
                    if (s->period > 0.0) {
                        while (p.x < u0 - eps) p.x += s->period;
                        while (p.x > u1 + eps) p.x -= s->period;
                    }
                    if (s->vPeriod > 0.0) {
                        while (p.y < v0 - eps) p.y += s->vPeriod;
                        while (p.y > v1 + eps) p.y -= s->vPeriod;
                    }
                };
                for (auto& p : all) normalize(p);
                for (auto& list : samples) for (auto& p : list) normalize(p);

                for (const auto& list : samples) {
                    for (size_t i = 0; i < list.size(); ++i) {
                        const Vec2d& pa = list[i];
                        const Vec2d& pb = list[(i + 1u) % list.size()];
                        const bool ok = (near(pa.x, u0) && near(pb.x, u0)) ||
                                        (near(pa.x, u1) && near(pb.x, u1)) ||
                                        (near(pa.y, v0) && near(pb.y, v0)) ||
                                        (near(pa.y, v1) && near(pb.y, v1));
                        if (!ok) {
                            return ev.fail("non-rectangular trimmed " + s->typeName + " face #" + std::to_string(face.id));
                        }
                    }
                }

                auto uniqueSorted = [&](std::vector<f64> arr) {
                    std::sort(arr.begin(), arr.end());
                    std::vector<f64> outU;
                    for (f64 v : arr) {
                        if (outU.empty() || !near(v, outU.back())) outU.push_back(v);
                    }
                    return outU;
                };
                std::vector<f64> rawU{u0, u1}, rawV{v0, v1};
                for (const auto& p : all) {
                    if (near(p.y, v0) || near(p.y, v1)) rawU.push_back(p.x);
                    if (near(p.x, u0) || near(p.x, u1)) rawV.push_back(p.y);
                }
                const auto U = uniqueSorted(std::move(rawU));
                const auto V = uniqueSorted(std::move(rawV));

                for (size_t i = 0; i + 1 < U.size(); ++i) {
                    for (size_t j = 0; j + 1 < V.size(); ++j) {
                        const Vec2d corners[4] = {
                            {U[i], V[j]}, {U[i + 1], V[j]}, {U[i + 1], V[j + 1]}, {U[i], V[j + 1]}
                        };
                        std::vector<RawEdgeRef> refs;
                        refs.reserve(4);
                        for (int k = 0; k < 4; ++k) {
                            const Vec2d& ca = corners[k];
                            const Vec2d& cb = corners[(k + 1) & 3];
                            EdgeCurveMeta meta{};
                            meta.source = EdgeCurveMeta::Source::SurfaceLine;
                            meta.surf = s.get();
                            meta.uvA = ca;
                            meta.uvB = cb;
                            meta.a = 0.0;
                            meta.b = 1.0;
                            std::array<Vec3d, 4> cp{};
                            if (!fitCubic([&](f64 t, Vec3d& outP) { return meta.evaluate(t, outP); }, 0.0, 1.0, cp)) return false;
                            RawEdgeRef ref{};
                            if (!addSegment(cp, meta, ref)) return false;
                            refs.push_back(ref);
                        }
                        if (!face.forward) refs = reverseLoop(refs);
                        cells.push_back({{std::move(refs)}, s, true, {U[i], U[i + 1], V[j], V[j + 1]}});
                    }
                }
            }

            // Split shared B-rep edges at vertices introduced by adjacent parameter grids
            std::unordered_set<u32> activeEdges;
            std::unordered_set<u32> activeVertSet;
            for (const auto& c : cells) {
                for (const auto& l : c.loops) {
                    for (const auto& ref : l) {
                        activeEdges.insert(ref.edge);
                        activeVertSet.insert(segs[ref.edge].a);
                        activeVertSet.insert(segs[ref.edge].b);
                    }
                }
            }
            std::vector<u32> orderedVerts(activeVertSet.begin(), activeVertSet.end());
            std::sort(orderedVerts.begin(), orderedVerts.end(), [&](u32 i, u32 j) { return vPos[i].x < vPos[j].x; });

            std::unordered_map<u32, std::vector<RawEdgeRef>> replacements;
            std::vector<u32> activeEdgeList(activeEdges.begin(), activeEdges.end());
            std::sort(activeEdgeList.begin(), activeEdgeList.end());
            for (u32 eid : activeEdgeList) {
                const auto meta = segs[eid].meta;
                if (meta.source == EdgeCurveMeta::Source::None) continue;
                const u32 ea = segs[eid].a, eb = segs[eid].b;
                const std::array<Vec3d, 4> C{vPos[ea], vPos[ea] + segs[eid].ha, vPos[eb] + segs[eid].hb, vPos[eb]};
                Vec3d lo = C[0], hi = C[0];
                for (int k = 1; k < 4; ++k) {
                    lo.x = std::min(lo.x, C[k].x); lo.y = std::min(lo.y, C[k].y); lo.z = std::min(lo.z, C[k].z);
                    hi.x = std::max(hi.x, C[k].x); hi.y = std::max(hi.y, C[k].y); hi.z = std::max(hi.z, C[k].z);
                }
                lo = lo - Vec3d{1e-6, 1e-6, 1e-6};
                hi = hi + Vec3d{1e-6, 1e-6, 1e-6};

                struct Cut { f64 t; u32 vid; };
                std::vector<Cut> cuts{{meta.a, ea}, {meta.b, eb}};

                size_t left = 0, right = orderedVerts.size();
                while (left < right) {
                    const size_t mid = (left + right) >> 1;
                    if (vPos[orderedVerts[mid]].x < lo.x) left = mid + 1;
                    else right = mid;
                }
                const f64 tMin = std::min(meta.a, meta.b), tMax = std::max(meta.a, meta.b);
                for (size_t i = left; i < orderedVerts.size() && vPos[orderedVerts[i]].x <= hi.x; ++i) {
                    const u32 vid = orderedVerts[i];
                    if (vid == ea || vid == eb) continue;
                    const Vec3d& vp = vPos[vid];
                    if (vp.x < lo.x || vp.x > hi.x || vp.y < lo.y || vp.y > hi.y || vp.z < lo.z || vp.z > hi.z) continue;
                    const Vec3d P = ev.fromMm(vp);
                    f64 t = 0.0;
                    if (!ev.closestOnRange([&](f64 u, Vec3d& q) { return meta.evaluate(u, q); }, tMin, tMax, P, t)) return false;
                    const f64 fraction = (t - meta.a) / (meta.b - meta.a);
                    if (fraction > 1e-8 && fraction < 1.0 - 1e-8) {
                        Vec3d ft{};
                        if (!meta.evaluate(t, ft)) return ev.fail("invalid rational evaluation");
                        if (length(ft - P) * ev.scale < 1e-6) cuts.push_back({t, vid});
                    }
                }
                if (cuts.size() <= 2u) continue;
                const f64 dirSign = (meta.b >= meta.a) ? 1.0 : -1.0;
                std::sort(cuts.begin(), cuts.end(), [&](const Cut& ca, const Cut& cb) {
                    return (ca.t - cb.t) * dirSign < 0.0;
                });
                std::vector<RawEdgeRef> refs;
                refs.reserve(cuts.size() - 1u);
                for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                    std::array<Vec3d, 4> cp{};
                    if (!fitCubic([&](f64 u, Vec3d& q) { return meta.evaluate(u, q); }, cuts[i].t, cuts[i + 1].t, cp)) return false;
                    EdgeCurveMeta subMeta = meta;
                    subMeta.a = cuts[i].t;
                    subMeta.b = cuts[i + 1].t;
                    RawEdgeRef ref{};
                    if (!addSegment(cp, subMeta, ref)) return false;
                    refs.push_back(ref);
                }
                replacements.emplace(eid, std::move(refs));
            }

            if (!replacements.empty()) {
                for (auto& cell : cells) {
                    for (auto& loop : cell.loops) {
                        std::vector<RawEdgeRef> nextLoop;
                        nextLoop.reserve(loop.size());
                        for (const auto& ref : loop) {
                            if (auto it = replacements.find(ref.edge); it != replacements.end()) {
                                const auto rep = ref.reversed ? reverseLoop(it->second) : it->second;
                                nextLoop.insert(nextLoop.end(), rep.begin(), rep.end());
                            } else {
                                nextLoop.push_back(ref);
                            }
                        }
                        loop = std::move(nextLoop);
                    }
                }
            }

            // Compact into canonical SplineCageData (retaining only authored cell edges & original v#/s# IDs)
            std::vector<u8> segUsed(segs.size(), 0u);
            for (const auto& c : cells) {
                for (const auto& l : c.loops) {
                    for (const auto& ref : l) segUsed[ref.edge] = 1u;
                }
            }
            std::vector<u32> segRemap(segs.size(), kInvalidU32);
            std::vector<u32> vertRemap(vPos.size(), kInvalidU32);
            SplineCageData cage{};
            cage.version = 2;
            cage.approxAngle = 5.0;
            cage.nextId = nextId;

            auto ensureVert = [&](u32 oldV) -> u32 {
                if (vertRemap[oldV] != kInvalidU32) return vertRemap[oldV];
                const u32 nv = static_cast<u32>(cage.vertices.size());
                cage.vertices.push_back({vIdStr[oldV], vPos[oldV]});
                vertRemap[oldV] = nv;
                return nv;
            };
            for (size_t si = 0; si < segs.size(); ++si) {
                if (!segUsed[si]) continue;
                const auto& sr = segs[si];
                const u32 na = ensureVert(sr.a);
                const u32 nb = ensureVert(sr.b);
                const u32 ns = static_cast<u32>(cage.segments.size());
                segRemap[si] = ns;
                SplineSegment ss{};
                ss.id = sr.id;
                ss.a = na;
                ss.b = nb;
                ss.ha = sr.ha;
                ss.hb = sr.hb;
                ss.sequence = sr.seqId;
                cage.segments.push_back(std::move(ss));
                SplineSequence seq{};
                seq.id = sr.seqId;
                seq.closed = false;
                seq.first = na;
                seq.segments = {ns};
                cage.sequences.push_back(std::move(seq));
            }


            std::vector<f32> positions;
            std::vector<u32> indices;
            std::unordered_map<std::string, u32> canonical;
            std::vector<Vec3d> posD; // Float64 positions for exact interior error check

            for (size_t ci = 0; ci < cells.size(); ++ci) {
                const auto& cell = cells[ci];
                cage_resolver::ResolvedCell fill{};
                fill.id = static_cast<u32>(ci);
                fill.planar = cell.surf->planar;
                fill.loops.resize(cell.loops.size());
                u32 totalSides = 0;
                for (size_t li = 0; li < cell.loops.size(); ++li) {
                    fill.loops[li].reserve(cell.loops[li].size());
                    for (const auto& ref : cell.loops[li]) {
                        fill.loops[li].push_back({segRemap[ref.edge], ref.reversed});
                    }
                    totalSides += static_cast<u32>(cell.loops[li].size());
                }
                fill.sides = totalSides;

                surface_builder::BuildSplineCellOptions cellOpts{};
                cellOpts.angle = 3;
                surface_builder::BuiltSplineCell raw{};
                std::string cellErr;
                if (!surface_builder::buildSplineCell(cage, fill, cellOpts, raw, &cellErr)) {
                    return ev.fail(cellErr.empty() ? "surface cell build failed" : cellErr);
                }

                const size_t nv = raw.positions.size() / 3u;
                std::vector<const std::string*> boundaryKeyByVert(nv, nullptr);
                for (const auto& [k, vid] : raw.boundary) {
                    if (vid < nv) boundaryKeyByVert[vid] = &k;
                }

                std::vector<u32> vmap;
                vmap.reserve(nv);
                for (size_t j = 0; j < nv; ++j) {
                    const std::string* key = boundaryKeyByVert[j];
                    if (key) {
                        if (auto it = canonical.find(*key); it != canonical.end()) {
                            vmap.push_back(it->second);
                            continue;
                        }
                    }
                    Vec3d P{raw.positions[j * 3u], raw.positions[j * 3u + 1u], raw.positions[j * 3u + 2u]};
                    if (!cell.surf->planar && !key) {
                        Vec2d uv{};
                        if (!cell.surf->inverse(ev.fromMm(P), ev.tolerance, uv, ev.error)) return false;
                        Vec3d proj{};
                        if (!cell.surf->evaluate(uv.x, uv.y, proj)) return ev.fail("invalid rational evaluation");
                        P = ev.mm(proj);
                    }
                    const u32 vid = static_cast<u32>(posD.size());
                    posD.push_back(P);
                    positions.push_back(static_cast<f32>(P.x));
                    positions.push_back(static_cast<f32>(P.y));
                    positions.push_back(static_cast<f32>(P.z));
                    vmap.push_back(vid);
                    if (key) canonical.emplace(*key, vid);
                }

                if (cell.hasDomain && !vmap.empty()) {
                    const f64 u0 = cell.domain[0], u1 = cell.domain[1], v0 = cell.domain[2], v1 = cell.domain[3];
                    const Vec3d origin = posD[vmap[0]];
                    f64 span = 0.0;
                    for (u32 id : vmap) span = std::max(span, length(posD[id] - origin));
                    const f64 limit = std::max(0.003, span * 0.001);
                    static constexpr f64 kGrid[3] = {0.25, 0.5, 0.75};
                    for (f64 u : kGrid) {
                        for (f64 v : kGrid) {
                            Vec3d sp{};
                            if (!cell.surf->evaluate(u0 + (u1 - u0) * u, v0 + (v1 - v0) * v, sp)) {
                                return ev.fail("surface interior cannot be tessellated with a bounded error");
                            }
                            const Vec3d P = ev.mm(sp);
                            if (!std::isfinite(P.x) || !std::isfinite(P.y) || !std::isfinite(P.z)) {
                                return ev.fail("surface interior cannot be tessellated with a bounded error");
                            }
                            f64 bestDist = std::numeric_limits<f64>::infinity();
                            for (size_t j = 0; j + 2 < raw.indices.size(); j += 3) {
                                const f64 d = triangleDistance(
                                    P,
                                    posD[vmap[raw.indices[j]]],
                                    posD[vmap[raw.indices[j + 1u]]],
                                    posD[vmap[raw.indices[j + 2u]]]);
                                if (d < bestDist) bestDist = d;
                            }
                            if (bestDist > limit) {
                                return ev.fail("surface interior cannot be tessellated with a bounded error");
                            }
                        }
                    }
                }

                for (u32 idx : raw.indices) indices.push_back(vmap[idx]);
                if (indices.size() > UINT32_MAX) return ev.fail("triangle index overflow");
            }

            if (out.parts.size() >= UINT32_MAX) return ev.fail("part index overflow");
            std::string partName;
            if (!a->empty() && (*a)[0].kind == StepVal::Kind::Str && !(*a)[0].str.empty()) {
                partName = (*a)[0].str;
            } else {
                partName = "STEP part " + std::to_string(out.parts.size() + 1u);
            }
            out.parts.push_back({std::move(partName), std::move(positions), std::move(indices)});
            return true;
        };

        if (!buildSolid()) {
            lastSolidError = ev.error.empty() ? "STEP: failed to build solid" : ev.error;
        }
    }

    if (out.parts.empty()) {
        if (outError) *outError = lastSolidError.empty() ? "STEP: no supported B-rep solids or surface shells" : lastSolidError;
        return false;
    }
    return true;
}

} // namespace frame::io
