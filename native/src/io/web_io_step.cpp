#include "io/field_reader.hpp"
#include "io/web_io.hpp"
#include "core/text_encoding.hpp"

#include "geometry/cage_resolver.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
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

    const std::span<const StepVal>* part(std::string_view type) const {
        for (const auto& c : components) if (c.type == type) return &c.args;
        return nullptr;
    }

    const std::string& name() const {
        static const std::string empty;
        const auto& args = components.front().args;
        return !args.empty() && args.front().kind == StepVal::Kind::Str ? args.front().str : empty;
    }
};

// All argument spans borrow the backing lists for the lifetime of the document.
struct Document {
    std::vector<std::vector<StepVal>> lists;
    std::unordered_map<u64, StepEntity> entities;
    std::vector<u64> entityOrder;

    Document() = default;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
};

StepVal reference(u64 id) {
    StepVal ref{};
    ref.kind = StepVal::Kind::Ref;
    ref.ref = id;
    return ref;
}

struct StepCtx {
    std::string_view text;
    size_t at = 0;
    // Nested lists borrow flat storage. Neither reading nor releasing a
    // deeply nested value recurses on the host stack.
    std::vector<std::vector<StepVal>> lists;
    std::vector<u64> refs;
    std::string error{};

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

    static std::string decodeStepX2(std::string_view raw) {
        std::string out;
        out.reserve(raw.size());
        size_t i = 0;
        while (i < raw.size()) {
            if (i + 4 <= raw.size() && raw[i] == '\\' && (raw[i + 1] == 'X' || raw[i + 1] == 'x') &&
                raw[i + 2] == '2' && raw[i + 3] == '\\') {
                size_t j = i + 4;
                while (j < raw.size() && unicode::hexDigit(raw[j]) >= 0) ++j;
                if (j > i + 4 && j + 4 <= raw.size() && raw[j] == '\\' &&
                    (raw[j + 1] == 'X' || raw[j + 1] == 'x') && raw[j + 2] == '0' && raw[j + 3] == '\\') {
                    const size_t hexStart = i + 4;
                    const size_t hexLen = j - hexStart;
                    for (size_t k = 0; k + 4 <= hexLen; k += 4) {
                        const u32 cu = static_cast<u32>((unicode::hexDigit(raw[hexStart + k]) << 12) |
                                                        (unicode::hexDigit(raw[hexStart + k + 1]) << 8) |
                                                        (unicode::hexDigit(raw[hexStart + k + 2]) << 4) |
                                                        unicode::hexDigit(raw[hexStart + k + 3]));
                        if (cu >= 0xD800u && cu <= 0xDBFFu && k + 8 <= hexLen) {
                            const u32 lo = static_cast<u32>((unicode::hexDigit(raw[hexStart + k + 4]) << 12) |
                                                            (unicode::hexDigit(raw[hexStart + k + 5]) << 8) |
                                                            (unicode::hexDigit(raw[hexStart + k + 6]) << 4) |
                                                            unicode::hexDigit(raw[hexStart + k + 7]));
                            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                                unicode::appendCodePoint(out, 0x10000u + ((cu - 0xD800u) << 10) + (lo - 0xDC00u));
                                k += 4;
                                continue;
                            }
                        }
                        unicode::appendCodePoint(out, cu);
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
                if (ref > (std::numeric_limits<u64>::max() - d) / 10ull) return fail("invalid reference number");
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
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            const size_t end = text.find_first_of(" \t\n\r\f\v,);/", at);
            const auto field = text.substr(at, end - at);
            f64 value;
            if (!parseScientificField(field, value)) return fail("non-finite number");
            at += field.size();
            out = StepVal{};
            out.kind = StepVal::Kind::Num;
            out.num = value;
            return true;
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
    size_t p = 0, q = 0, rows = 0, cols = 1;
    std::vector<Vec3d> cp;
    std::vector<f64> weights;
    std::vector<f64> U, V;
    // Evaluations within one import reuse storage sized by the actual spline degrees.
    mutable std::vector<f64> basis;
    f64 uMin = 0.0, uMax = 1.0;
    f64 vMin = 0.0, vMax = 1.0;

    // Every knot interval contributes samples even when its parameter width is tiny.
    static std::vector<f64> axis(const std::vector<f64>& knots, size_t degree, size_t count) {
        std::vector<f64> values;
        size_t spans = 0;
        for (size_t i = degree; i < count; ++i) spans += knots[i] != knots[i + 1];
        ExpansionBudget memory{ExpansionBudget::remainingBytes()};
        if (spans > (values.max_size() - 1) / degree || !memory.reserve(values, spans * degree + 1)) return {};
        for (size_t i = degree; i < count; ++i) {
            if (knots[i] == knots[i + 1]) continue;
            for (size_t j = 0; j < degree; ++j)
                values.push_back(std::lerp(knots[i], knots[i + 1], f64(j) / f64(degree)));
        }
        values.push_back(knots[count]);
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

    static size_t evalBasis(f64 t, size_t degree, const std::vector<f64>& knots,
                            size_t count, f64* values) {
        t = std::clamp(t, knots[degree], knots[count]);
        size_t lo = degree, hi = count;
        while (hi - lo > 1) {
            const size_t m = lo + (hi - lo) / 2;
            if (t < knots[m]) hi = m;
            else lo = m;
        }
        values[0] = 1.0;
        for (size_t j = 1; j <= degree; ++j) {
            f64 saved = 0.0;
            for (size_t i = 0; i < j; ++i) {
                const f64 left = t - knots[lo + 1 - j + i];
                const f64 right = knots[lo + 1 + i] - t;
                const f64 den = right + left;
                const f64 temp = den == 0.0 ? 0.0 : values[i] / den;
                values[i] = saved + right * temp;
                saved = left * temp;
            }
            values[j] = saved;
        }
        return lo - degree;
    }

    bool evaluate(f64 u, f64 v, Vec3d& out) const {
        f64* nu = basis.data();
        f64* nv = nu + p + 1;
        const size_t row = evalBasis(u, p, U, rows, nu);
        const size_t col = q ? evalBasis(v, q, V, cols, nv) : 0;
        if (!q) nv[0] = 1.0;

        Vec3d acc{};
        f64 sum = 0.0;
        for (size_t a = 0; a <= p; ++a) {
            for (size_t b = 0; b <= q; ++b) {
                const size_t idx = (row + a) * cols + col + b;
                const f64 w = nu[a] * nv[b] * (weights.empty() ? 1.0 : weights[idx]);
                sum += w;
                acc = acc + cp[idx] * w;
            }
        }
        if (!(sum > 0.0) || !std::isfinite(sum)) return false;
        out = acc * (1.0 / sum);
        return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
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
    // A single polynomial span can occupy an arbitrarily small part of the
    // parameter domain. Project and fit over the same directed knot intervals.
    template<class Visit>
    bool spans(f64 a, f64 b, Visit visit) const {
        if (kind != Kind::BSpline || a == b) return visit(a, b);
        const auto split = [&](auto first, auto last, auto before) {
            for (auto k = std::upper_bound(first, last, a, before); k != last && before(*k, b); ++k) {
                if (*k == a) continue;
                if (!visit(a, *k)) return false;
                a = *k;
            }
            return visit(a, b);
        };
        return a < b ? split(bs.U.begin(), bs.U.end(), std::less{})
                     : split(bs.U.rbegin(), bs.U.rend(), std::greater{});
    }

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
    std::vector<f64> axisU, axisV;

    bool evaluate(f64 u, f64 v, Vec3d& out) const {
        switch (kind) {
        case Kind::Plane: break; // Planar faces use their contours directly.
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
        case Kind::Plane: break;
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
            Vec2d uv{bs.uMin, bs.vMin};
            f64 bestErr = std::numeric_limits<f64>::infinity();
            for (f64 u : axisU) for (f64 v : axisV) {
                Vec3d q{};
                if (!bs.evaluate(u, v, q)) { err = "STEP: invalid rational evaluation"; return false; }
                const f64 d = length(p - q);
                if (d == 0) { outUv = {u, v}; return true; }
                if (d < bestErr) { bestErr = d; uv = {u, v}; }
            }
            auto step = [](const std::vector<f64>& values, f64 t) {
                auto next = std::upper_bound(values.begin(), values.end(), t);
                if (next == values.end()) --next;
                const f64 width = *next - *(next - 1);
                return std::max(width * 1e-5, std::abs(t) * std::numeric_limits<f64>::epsilon());
            };
            while (bestErr > 0.0) {
                const f64 du = step(axisU, uv.x), dv = step(axisV, uv.y);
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
                if (!(det > 0.0)) break;
                const f64 nu = uv.x - (bb * dot(A, D) - ab * dot(B, D)) / det;
                const f64 nv = uv.y - (aa * dot(B, D) - ab * dot(A, D)) / det;
                if (!std::isfinite(nu) || !std::isfinite(nv)) break;
                Vec2d trial{std::clamp(nu, bs.uMin, bs.uMax), std::clamp(nv, bs.vMin, bs.vMax)};
                // Accept only improving steps and shorten overshoots until the
                // parameter can no longer change in Float64.
                bool improved = false;
                while (trial.x != uv.x || trial.y != uv.y) {
                    Vec3d next{};
                    if (!bs.evaluate(trial.x, trial.y, next)) { err = "STEP: invalid rational evaluation"; return false; }
                    const f64 d = length(next - p);
                    if (d < bestErr) { uv = trial; bestErr = d; improved = true; break; }
                    const Vec2d half{std::midpoint(uv.x, trial.x), std::midpoint(uv.y, trial.y)};
                    if (half.x == trial.x && half.y == trial.y) break;
                    trial = half;
                }
                if (!improved) break;
            }
            if (bestErr > tolerance * 2.0) {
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
    const std::unordered_map<u64, StepEntity>& entities;
    const std::vector<u64>& entityOrder;
    std::unordered_map<u64, std::shared_ptr<StepCurve>> curveCache{};
    std::unordered_map<u64, std::shared_ptr<StepSurface>> surfaceCache{};
    f64 scale = 1.0;
    f64 tolerance = 0.001;
    std::string error{};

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
        if (type.empty()) return &e->components.front().args;
        if (const auto* args = e->part(type)) return args;
        fail("expected " + std::string(type) + " at #" + std::to_string(r.ref));
        return nullptr;
    }

    bool hasComp(const StepVal& r, std::string_view type) const {
        if (r.kind != StepVal::Kind::Ref) return false;
        const StepEntity* e = findEnt(r.ref);
        return e && e->part(type);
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
        const Vec3d s = a * (1.0 / std::max(m, std::numeric_limits<f64>::min()));
        out = s * (1.0 / length(s));
        return true;
    }

    bool readVec3(const StepVal& v, Vec3d& out) {
        if (v.kind != StepVal::Kind::List || v.list.size() != 3) return fail("expected 3D coordinates");
        return readNum(v.list[0], out.x) && readNum(v.list[1], out.y) && readNum(v.list[2], out.z);
    }

    bool readPoint(const StepVal& r, Vec3d& out) {
        const StepVal* val = &r;
        std::unordered_set<u64> seen;
        while (hasComp(*val, "VERTEX_POINT")) {
            if (!seen.emplace(val->ref).second) return fail("cyclic VERTEX_POINT");
            const auto& args = *getArgs(*val, "VERTEX_POINT");
            if (args.size() < 2) return fail("invalid VERTEX_POINT");
            val = &args[1];
        }
        const auto* a = getArgs(*val, "CARTESIAN_POINT");
        if (!a || a->size() < 2) return fail("expected 3D point");
        return readVec3((*a)[1], out);
    }

    bool readDirection(const StepVal& r, Vec3d& out) {
        const auto* a = getArgs(r, "DIRECTION");
        if (!a || a->size() < 2) return fail("expected 3D direction");
        Vec3d v{};
        return readVec3((*a)[1], v) && unitVec(v, out);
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

    bool unitScale(const StepVal& unit, f64& out) {
        std::unordered_set<u64> seen;
        const StepVal* ref = &unit;
        std::vector<f64> factors;
        for (;;) {
            const auto& r = *ref;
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
                for (auto it = factors.rbegin(); it != factors.rend(); ++it) out *= *it;
                return (std::isfinite(out) && out > 0.0) || fail("invalid length scale");
            }
            if (!hasComp(r, "CONVERSION_BASED_UNIT")) return fail("unsupported length unit");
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
            if (!(factor > 0)) return fail("invalid length scale");
            factors.push_back(factor);
            ref = &(*m)[1];
        }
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
        const StepVal& refsVal = (*base)[off + (isSurface ? 2u : 1u)];
        if (refsVal.kind != StepVal::Kind::List || refsVal.list.empty()) return fail("invalid spline knots");

        out = BSplineData{};
        out.rows = refsVal.list.size();
        if (isSurface) {
            out.cols = refsVal.list.front().list.size();
            if (!out.cols) return fail("invalid rational control net");
            for (const auto& row : refsVal.list) {
                if (row.kind != StepVal::Kind::List || row.list.size() != out.cols) return fail("invalid rational control net");
            }
        }
        auto validDegree = [](f64 deg, size_t count) {
            return deg >= 1.0 && deg < static_cast<f64>(count) && std::trunc(deg) == deg;
        };
        if (!validDegree(pF, out.rows) || (isSurface && !validDegree(qF, out.cols))) return fail("invalid spline degree");
        const size_t p = out.p = static_cast<size_t>(pF);
        const size_t q = out.q = static_cast<size_t>(qF);
        if (out.rows > out.cp.max_size() / out.cols) return fail("control net size overflow");
        out.cp.reserve(out.rows * out.cols);
        out.basis.resize(p + q + 2);
        auto readRow = [&](std::span<const StepVal> row) {
            for (const auto& pt : row) {
                if (!readPoint(pt, out.cp.emplace_back())) return false;
            }
            return true;
        };
        if (isSurface) {
            for (const auto& row : refsVal.list) if (!readRow(row.list)) return false;
        } else if (!readRow(refsVal.list)) return false;

        if (hasComp(r, ratType)) {
            const auto* ra = getArgs(r, ratType);
            if (!ra || ra->empty() || (*ra)[0].kind != StepVal::Kind::List) return fail("invalid rational control net");
            const auto& wList = (*ra)[0].list;
            out.weights.reserve(out.cp.size());
            auto readWeights = [&](std::span<const StepVal> row, size_t count) {
                if (row.size() != count) return fail("invalid rational control net");
                for (const auto& wv : row) {
                    f64 w = 0.0;
                    if (!readNum(wv, w) || !(w > 0.0)) return fail("invalid rational control net");
                    out.weights.push_back(w);
                }
                return true;
            };
            if (isSurface) {
                if (wList.size() != out.rows) return fail("invalid rational control net");
                for (const auto& row : wList) if (!readWeights(row.list, out.cols)) return false;
            } else if (!readWeights(wList, out.rows)) return false;
        }

        const auto* kFull = simple ? base : getArgs(r, knotType);
        if (!kFull) return false;
        const size_t kOff = simple ? (off + (isSurface ? 7u : 5u)) : 0u;
        const size_t kNeed = isSurface ? (kOff + 4u) : (kOff + 2u);
        if (kFull->size() < kNeed) return fail("invalid spline knots");

        auto expandKnots = [&](const StepVal& countsV, const StepVal& valsV, size_t count, size_t deg, std::vector<f64>& dst) -> bool {
            if (countsV.kind != StepVal::Kind::List || valsV.kind != StepVal::Kind::List ||
                countsV.list.size() != valsV.list.size()) return fail("invalid spline knots");
            if (count >= dst.max_size() - deg) return fail("knot vector size overflow");
            const size_t required = count + deg + 1;
            dst.reserve(required);
            f64 prev = 0.0;
            for (size_t i = 0; i < countsV.list.size(); ++i) {
                f64 nF = 0.0, v = 0.0;
                if (!readNum(countsV.list[i], nF) || !readNum(valsV.list[i], v)) return false;
                if (!(nF >= 1.0 && nF <= static_cast<f64>(std::min(deg + 1, required - dst.size()))) ||
                    nF != std::trunc(nF) || (i && v <= prev)) return fail("invalid knot multiplicity");
                prev = v;
                dst.insert(dst.end(), static_cast<size_t>(nF), v);
            }
            if (dst.size() != required || !(dst[deg] < dst[count])) return fail("inconsistent spline knots");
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
    bool closestOnRange(EvalFn&& evaluate, f64 a, f64 b, const Vec3d& p, f64& outT,
                        const StepCurve* curve = nullptr) {
        if (b < a) std::swap(a, b);
        f64 best = std::numeric_limits<f64>::infinity();
        auto sample = [&](f64 t, f64& distance) {
            Vec3d value{};
            if (!evaluate(t, value)) return fail("invalid rational evaluation");
            distance = length(value - p);
            if (distance < best) { best = distance; outT = t; }
            return true;
        };
        f64 measured;
        if (!sample(a, measured) || !sample(b, measured)) return false;
        if (best == 0 || a == b) return true;
        const size_t degree = curve && curve->kind == StepCurve::Kind::BSpline ? curve->bs.p : 3;
        const auto search = [&](f64 start, f64 end) {
            if (best == 0) return true;
            // Bracket local minima within each polynomial span, then refine
            // until no distinct Float64 parameters remain in the bracket.
            f64 x0 = start, x1 = start, d0 = best, d1;
            if (!sample(x1, d1)) return false;
            const size_t steps = degree * 2;
            for (size_t i = 1; i <= steps && best > 0; ++i) {
                const f64 x2 = std::lerp(start, end, f64(i) / f64(steps));
                f64 d2;
                if (!sample(x2, d2)) return false;
                const bool last = i == steps && d2 < d1;
                if (best > 0 && (last || (d1 <= d2 && (i == 1 || d1 <= d0)))) {
                    f64 lo = last ? x1 : x0, hi = x2;
                    while (lo < hi && best > 0) {
                        const f64 x = std::lerp(lo, hi, 1.0 / 3.0);
                        const f64 y = std::lerp(lo, hi, 2.0 / 3.0);
                        if (!(lo < x && x < y && y < hi)) break;
                        f64 dx, dy;
                        if (!sample(x, dx) || !sample(y, dy)) return false;
                        if (dx < dy) hi = y;
                        else lo = x;
                    }
                }
                x0 = x1; x1 = x2; d0 = d1; d1 = d2;
            }
            return true;
        };
        return curve ? curve->spans(a, b, search) : search(a, b);
    }

    bool closestOnCurve(const StepCurve& c, const Vec3d& p, f64& outT) {
        if (c.kind != StepCurve::Kind::BSpline) {
            outT = c.inverse(p);
            return true;
        }
        return closestOnRange([&](f64 t, Vec3d& q) { return c.evaluate(t, q); }, c.rangeA, c.rangeB, p, outT, &c);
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
            if (type != "SURFACE_CURVE" && type != "SEAM_CURVE" && type != "INTERSECTION_CURVE" && type != "TRIMMED_CURVE") break;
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
        if (type == "SURFACE_CURVE" || type == "SEAM_CURVE" || type == "INTERSECTION_CURVE") {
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
        } else if (type == "CIRCLE" || type == "ELLIPSE") {
            if (a->size() < (type == "CIRCLE" ? 3u : 4u)) { fail("invalid conic"); return nullptr; }
            c = std::make_shared<StepCurve>();
            c->kind = StepCurve::Kind::Conic;
            if (!readPlacement((*a)[1], c->f) || !readNum((*a)[2], c->rx)) return nullptr;
            if (type == "CIRCLE") c->ry = c->rx;
            else if (!readNum((*a)[3], c->ry)) return nullptr;
            if (!(c->rx > 0.0 && c->ry > 0.0)) { fail("invalid conic radius"); return nullptr; }
            c->period = 2.0 * kPi;
        } else if (hasComp(r, "B_SPLINE_CURVE") || type == "B_SPLINE_CURVE_WITH_KNOTS") {
            c = std::make_shared<StepCurve>();
            c->kind = StepCurve::Kind::BSpline;
            if (!readBSpline(r, false, c->bs)) return nullptr;
            c->rangeA = c->bs.uMin;
            c->rangeB = c->bs.uMax;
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
            const auto& bs = s->bs;
            s->axisU = BSplineData::axis(bs.U, bs.p, bs.rows);
            s->axisV = BSplineData::axis(bs.V, bs.q, bs.cols);
            if (s->axisU.size() < 2 || s->axisV.size() < 2) { fail("insufficient memory for spline axes"); return nullptr; }
        } else {
            if (a->size() < 2 || !readPlacement((*a)[1], s->f)) return nullptr;
            if (type == "PLANE") {
                s->kind = StepSurface::Kind::Plane;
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

bool readDocument(std::span<const u8> bytes, Document& doc, std::string* outError) {
    StepCtx ctx{};
    ctx.text = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    if (!ctx.take("ISO-10303-21;") || !ctx.take("HEADER;")) {
        if (outError) *outError = ctx.error;
        return false;
    }

    for (;;) {
        if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        if (ctx.startsWith("ENDSEC")) break;
        std::string type;
        StepVal args{};
        if (!ctx.parseWord(type) || !ctx.parseValue(args) || !ctx.take(";")) {
            if (outError) *outError = ctx.error;
            return false;
        }
    }
    if (!ctx.take("ENDSEC;")) { if (outError) *outError = ctx.error; return false; }
    if (!ctx.take("DATA;")) { if (outError) *outError = ctx.error; return false; }

    ctx.lists.clear();
    ctx.refs.clear();

    for (;;) {
        if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        if (ctx.startsWith("ENDSEC")) break;
        StepVal idVal{};
        if (!ctx.parseValue(idVal)) { if (outError) *outError = ctx.error; return false; }
        if (idVal.kind != StepVal::Kind::Ref || doc.entities.contains(idVal.ref)) {
            if (outError) *outError = "STEP: invalid or duplicate entity";
            return false;
        }
        if (!ctx.take("=") || !ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
        StepEntity ent{};
        ent.id = idVal.ref;
        const bool compound = ctx.at < ctx.text.size() && ctx.text[ctx.at] == '(';
        if (compound) ++ctx.at;
        do {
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
            if (!compound) break;
            if (!ctx.skipSpace()) { if (outError) *outError = ctx.error; return false; }
            if (ctx.at < ctx.text.size() && ctx.text[ctx.at] == ')') { ++ctx.at; break; }
        } while (true);
        if (!ctx.take(";")) { if (outError) *outError = ctx.error; return false; }
        doc.entityOrder.push_back(idVal.ref);
        doc.entities.emplace(idVal.ref, std::move(ent));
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
        if (!doc.entities.contains(ref)) {
            if (outError) *outError = "STEP: missing entity #" + std::to_string(ref);
            return false;
        }
    }
    doc.lists = std::move(ctx.lists);
    return true;
}

struct FaceRef {
    u64 id;
    bool reversed = false;
};

bool buildPart(StepEvaluator& ev, ExpansionBudget& expansion, std::span<const FaceRef> faces, StepPart& part) {
    auto& indices = part.indices;
    std::vector<Vec3d> posD;
    auto appendPoint = [&](const Vec3d& p, u32& id) {
        if (posD.size() >= UINT32_MAX || posD.size() >= part.vertices.max_size() / 3)
            return ev.fail("vertex index overflow");
        constexpr auto max = std::numeric_limits<f32>::max();
        if (!(std::abs(p.x) <= max && std::abs(p.y) <= max && std::abs(p.z) <= max)) return ev.fail("non-finite vertex");
        id = static_cast<u32>(posD.size());
        posD.push_back(p);
        return true;
    };

    // AP242 faces can share an indexed coordinate table.
    std::unordered_map<u64, u32> coordBase;
    auto appendTriangles = [&](std::span<const StepVal> args, bool reverse) {
        if (args.size() < 6 || args[5].kind != StepVal::Kind::List || args[5].list.empty())
            return ev.fail("invalid TRIANGULATED_FACE");
        const auto* coords = ev.getArgs(args[1], "COORDINATES_LIST");
        if (!coords || coords->size() < 3 || (*coords)[2].kind != StepVal::Kind::List)
            return ev.fail("invalid COORDINATES_LIST");
        const auto& points = (*coords)[2].list;
        if ((*coords)[1].kind != StepVal::Kind::Num || (*coords)[1].num != static_cast<f64>(points.size()))
            return ev.fail("invalid coordinate count");
        const auto [offset, first] = coordBase.try_emplace(args[1].ref, static_cast<u32>(posD.size()));
        if (first) {
            for (const auto& point : points) {
                Vec3d p{};
                u32 id;
                if (!ev.readVec3(point, p) || !appendPoint(ev.mm(p), id)) return false;
            }
        }
        if (args[5].list.size() > (UINT32_MAX - indices.size()) / 3) return ev.fail("triangle index overflow");
        for (const auto& tri : args[5].list) {
            if (tri.list.size() != 3) return ev.fail("invalid triangle");
            for (const auto& value : tri.list) {
                if (value.kind != StepVal::Kind::Num || value.num < 1.0 ||
                    value.num > static_cast<f64>(points.size()) || std::trunc(value.num) != value.num)
                    return ev.fail("triangle index out of range");
                indices.push_back(offset->second + (static_cast<u32>(value.num) - 1));
            }
            if (reverse) std::swap(indices[indices.size() - 2], indices.back());
        }
        return true;
    };

    auto surfaceError = [](f64 spanMm) { return std::max(0.003, spanMm * 0.001); };
    // Resolve the true B-spline surface before building the shared edge cage.
    // Extend a split across its strip so adjacent cells share the same vertices.
    auto splineGrid = [&](const StepSurface& surface, std::vector<f64>& U, std::vector<f64>& V) {
        const auto& bs = surface.bs;
        auto seed = [](std::vector<f64>& values, const std::vector<f64>& axis) {
            if (values.empty()) values = axis;
            else {
                const f64 low = values.front(), high = values.back();
                for (f64 t : axis) if (low < t && t < high) values.push_back(t);
                std::sort(values.begin(), values.end());
            }
            values.erase(std::unique(values.begin(), values.end()), values.end());
        };
        seed(U, surface.axisU);
        seed(V, surface.axisV);
        if (U.size() < 2 || V.size() < 2) return ev.fail("singular spline domain");
        auto refine = [](std::vector<f64>& axis, const std::vector<u8>& split) {
            for (size_t i = 0; i < split.size(); ++i) if (split[i]) {
                const f64 mid = std::midpoint(axis[i], axis[i + 1]);
                if (!(axis[i] < mid && mid < axis[i + 1])) return false;
                axis.push_back(mid);
            }
            std::sort(axis.begin(), axis.end());
            return true;
        };
        for (;;) {
            if (V.size() - 1 > (UINT32_MAX - indices.size()) / 6 / (U.size() - 1))
                return ev.fail("triangle index overflow");
            std::vector<u8> splitU(U.size() - 1), splitV(V.size() - 1);
            bool done = true;
            for (size_t i = 0; i < splitU.size(); ++i) for (size_t j = 0; j < splitV.size(); ++j) {
                if (splitU[i] && splitV[j]) continue;
                const f64 a = U[i], b = U[i + 1], c = V[j], d = V[j + 1];
                const f64 u = std::midpoint(a, b), v = std::midpoint(c, d);
                Vec3d p00, p10, p01, p11, pu0, pv0, pu1, pv1, center;
                if (!bs.evaluate(a, c, p00) || !bs.evaluate(b, c, p10) || !bs.evaluate(a, d, p01) ||
                    !bs.evaluate(b, d, p11) || !bs.evaluate(u, c, pu0) || !bs.evaluate(a, v, pv0) ||
                    !bs.evaluate(u, d, pu1) || !bs.evaluate(b, v, pv1) ||
                    !bs.evaluate(u, v, center)) return ev.fail("invalid rational evaluation");
                const f64 tolerance = surfaceError(length(p11 - p00) * ev.scale) / ev.scale;
                bool x = length(pu0 - (p00 + p10) * .5) > tolerance || length(pu1 - (p01 + p11) * .5) > tolerance;
                bool y = length(pv0 - (p00 + p01) * .5) > tolerance || length(pv1 - (p10 + p11) * .5) > tolerance;
                if (!x && !y && (length(center - (p00 + p11) * .5) > tolerance ||
                                 length(center - (p01 + p10) * .5) > tolerance)) x = y = true;
                if (x) splitU[i] = true;
                if (y) splitV[j] = true;
                if (x || y) done = false;
            }
            if (done) return true;
            if (!refine(U, splitU) || !refine(V, splitV)) return ev.fail("surface resolution exceeds numeric precision");
        }
    };

    // Entire finite parameter domains have no edge cage. Sample each non-empty knot
    // span and weld seams and poles while emitting one strip at a time.
    auto appendDomain = [&](const StepSurface& s, bool forward, f64 v0, f64 v1) {
        std::vector<f64> U, V;
        const bool sphere = s.kind == StepSurface::Kind::Sphere;
        const bool torus = s.kind == StepSurface::Kind::Torus;
        auto interval = [](std::vector<f64>& samples, f64 a, f64 b, size_t n) {
            for (size_t i = 0; i < n; ++i) samples.push_back(std::lerp(a, b, static_cast<f64>(i) / static_cast<f64>(n)));
        };
        if (sphere || torus) {
            // Match the three-degree angular sampling of trimmed spline cells.
            interval(U, 0, 2 * kPi, 120);
            if (torus) {
                interval(V, 0, 2 * kPi, 120);
            } else {
                interval(V, v0, v1, static_cast<size_t>(std::ceil((v1 - v0) * 60.0 / kPi)));
                V.push_back(v1);
            }
        } else if (s.kind == StepSurface::Kind::BSpline) {
            if (!splineGrid(s, U, V)) return false;
        } else return ev.fail("surface requires explicit bounds");
        const size_t cols = U.size() + (s.period > 0);
        const size_t rows = V.size() + torus;
        if (cols < 2 || rows < 2 || (rows - 1) > (UINT32_MAX - indices.size()) / 6 / (cols - 1))
            return ev.fail("invalid parameter grid");
        std::vector<u32> prev(cols), row(cols), first;
        auto triangle = [&](u32 a, u32 b, u32 c) {
            if (a != b && a != c && b != c) indices.insert(indices.end(), {a, forward ? b : c, forward ? c : b});
        };
        for (size_t j = 0; j < rows; ++j) {
            if (j == V.size()) {
                row = first;
            } else {
                const bool pole = sphere && std::abs(V[j]) == kPi * 0.5;
                for (size_t i = 0; i < U.size(); ++i) {
                    if (pole && i != 0) row[i] = row[0];
                    else {
                        Vec3d p{};
                        if (!s.evaluate(U[i], V[j], p)) return ev.fail("invalid rational evaluation");
                        if (!appendPoint(ev.mm(p), row[i])) return false;
                    }
                }
                if (s.period > 0) row.back() = row.front();
                if (!j && torus) first = row;
            }
            if (j) {
                for (size_t i = 1; i < cols; ++i) {
                    triangle(prev[i - 1], prev[i], row[i]);
                    triangle(prev[i - 1], row[i], row[i - 1]);
                }
            }
            row.swap(prev);
        }
        return true;
    };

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
            if (!std::isfinite(v)) return 0;
            const f64 q = std::round(v / 1e-7);
            if (q >= static_cast<f64>(INT64_MAX) || q < static_cast<f64>(INT64_MIN))
                return static_cast<i64>(std::hash<f64>{}(v));
            return static_cast<i64>(q);
        };
        const std::array<i64, 3> key{quantCoord(rel.x), quantCoord(rel.y), quantCoord(rel.z)};
        auto& bucket = vGrid[key];
        for (u32 cand : bucket) {
            if (length(vPos[cand] - P) <= 2e-7) {
                outIdx = cand;
                return true;
            }
        }
        if (vPos.size() >= UINT32_MAX || nextId == UINT32_MAX) return ev.fail("cage vertex index overflow");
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
        if (segs.size() >= UINT32_MAX || nextId > UINT32_MAX - 2) return ev.fail("cage segment index overflow");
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

    auto coordRoundoffTol = [](f64 baseTol, f64 maxAbsCoord) -> f64 {
        return std::max(baseTol, maxAbsCoord * 16.0 * std::numeric_limits<f64>::epsilon());
    };
    auto fitPiece = [&](auto&& evalFn, const EdgeCurveMeta& baseMeta, f64 ta, f64 tb,
                        std::vector<RawEdgeRef>& pieces, bool& split) -> bool {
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
        const bool closed = length(cpOff[3]) <= coordRoundoffTol(0.0, maxAbs);
        if (maxErr > coordRoundoffTol(ev.tolerance * 0.1, maxAbs) ||
            (closed && std::max(length(cpOff[1]), length(cpOff[2])) > coordRoundoffTol(0.0, maxAbs))) {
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

    auto addLine = [&](const Vec3d& a, const Vec3d& b, RawEdgeRef& ref) {
        const auto third = (b - a) * (1.0 / 3.0);
        return addSegment({a, a + third, b - third, b}, {}, ref);
    };
    std::unordered_map<u64, std::vector<RawEdgeRef>> sourceEdges;
    auto getEdgePieces = [&](const StepVal& r) -> const std::vector<RawEdgeRef>* {
        if (r.kind != StepVal::Kind::Ref) { ev.fail("missing entity #0"); return nullptr; }
        if (auto it = sourceEdges.find(r.ref); it != sourceEdges.end()) return &it->second;
        const auto* e = ev.getArgs(r, "EDGE_CURVE");
        if (!e || e->size() < 5) { ev.fail("invalid EDGE_CURVE"); return nullptr; }
        Vec3d P{}, Q{};
        if (!ev.readPoint((*e)[1], P) || !ev.readPoint((*e)[2], Q)) return nullptr;
        bool forward = true;
        if (!ev.readTruth((*e)[4], forward)) return nullptr;
        auto c = ev.getCurve((*e)[3]);
        if (!c) return nullptr;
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
        std::vector<RawEdgeRef> pieces;
        auto eval = [&](f64 t, Vec3d& outP) { return c->evaluate(t, outP); };
        const auto fit = [&](f64 a, f64 b, bool& split) { return fitPiece(eval, meta, a, b, pieces, split); };
        if (!c->spans(ta, tb, [&](f64 a, f64 b) {
            constexpr auto cost = sizeof(SplineSegment) + sizeof(RawEdgeRef) + sizeof(EdgeCurveMeta);
            return (a == ta || expansion.take(cost)) && fitIntervals(a, b, expansion, cost, fit);
        })) {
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

    for (const auto& [id, reversed] : faces) {
        const auto r = reference(id);
        const auto* f = ev.getArgs(r);
        if (!f) return false;
        if (ev.hasComp(r, "TRIANGULATED_FACE")) {
            if (!appendTriangles(*f, reversed)) return false;
            continue;
        }
        if (f->size() < 2 || (*f)[1].kind != StepVal::Kind::List) return ev.fail("invalid face");
        const auto& loops = (*f)[1].list;
        const bool faceted = ev.hasComp(r, "FACE");
        bool faceFwd = true;
        if (!faceted && (f->size() < 4 || !ev.readTruth((*f)[3], faceFwd))) return ev.fail("invalid ADVANCED_FACE");
        faceFwd ^= reversed;
        std::shared_ptr<StepSurface> s;
        if (faceted) {
            s = std::make_shared<StepSurface>();
        } else {
            s = ev.getSurface((*f)[2]);
            if (!s) return false;
        }
        if (loops.empty()) {
            if (!appendDomain(*s, faceFwd, -kPi * 0.5, kPi * 0.5)) return false;
            continue;
        }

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
            const bool poly = ev.hasComp((*ba)[1], "POLY_LOOP");
            const auto* loopArgs = ev.getArgs((*ba)[1], poly ? "POLY_LOOP" : "EDGE_LOOP");
            if (!loopArgs || loopArgs->size() < 2 || (*loopArgs)[1].kind != StepVal::Kind::List ||
                (*loopArgs)[1].list.empty()) return ev.fail("invalid face loop");
            bool boundOrient = true;
            if (!ev.readTruth((*ba)[2], boundOrient)) return false;

            std::vector<RawEdgeRef> refs;
            const auto& items = (*loopArgs)[1].list;
            if (poly) {
                if (items.size() < 3) return ev.fail("invalid POLY_LOOP");
                Vec3d last{};
                if (!ev.readPoint(items.back(), last)) return false;
                for (const auto& item : items) {
                    Vec3d p{};
                    if (!ev.readPoint(item, p) || !addLine(last, p, refs.emplace_back())) return false;
                    last = p;
                }
            } else {
                for (const auto& oriented : items) {
                    const auto* oe = ev.getArgs(oriented, "ORIENTED_EDGE");
                    if (!oe || oe->size() < 5) return ev.fail("invalid ORIENTED_EDGE");
                    const auto* pieces = getEdgePieces((*oe)[3]);
                    if (!pieces) return false;
                    bool edgeOrient = true;
                    if (!ev.readTruth((*oe)[4], edgeOrient)) return false;
                    if (edgeOrient) refs.insert(refs.end(), pieces->begin(), pieces->end());
                    else for (auto it = pieces->rbegin(); it != pieces->rend(); ++it)
                        refs.push_back({it->edge, !it->reversed});
                }
            }
            if (boundOrient == reversed) refs = reverseLoop(refs);

            BoundRec br{};
            br.outer = ev.hasComp(bVal, "FACE_OUTER_BOUND");
            br.refs = std::move(refs);
            if (s->kind == StepSurface::Kind::Plane) {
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
            if (s->kind == StepSurface::Kind::Plane) return ba.area > bb.area;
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
        if (s->kind == StepSurface::Kind::Plane) {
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
        const f64 eps = s->kind == StepSurface::Kind::BSpline
            ? 1e-5 * std::min({1.0, u1 - u0, v1 - v0}) : 1e-5;
        auto constVLoops = [&]() {
            for (const auto& l : samples) {
                if (l.empty()) return false;
                f64 lo = l[0].y, hi = l[0].y;
                for (const auto& p : l) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
                if (hi - lo >= eps) return false;
            }
            return true;
        };
        if (s->kind == StepSurface::Kind::Sphere && samples.size() == 1 && constVLoops()) {
            const auto& loop = samples.front();
            if (loop.size() < 2) return ev.fail("invalid spherical cap");
            if ((loop[1].x > loop[0].x) == face.forward) v1 = kPi * 0.5;
            else v0 = -kPi * 0.5;
            if (!appendDomain(*s, face.forward, v0, v1)) return false;
            continue;
        }
        if (s->period > 0.0 && face.loops.size() == 2u && constVLoops()) {
            u0 = 0.0;
            u1 = s->period;
            for (auto& p : all) {
                p.x = std::fmod(std::fmod(p.x, s->period) + s->period, s->period);
            }
        } else if (face.loops.size() != 1u) {
            return ev.fail("non-rectangular trimmed " + s->typeName + " face #" + std::to_string(face.id));
        }
        if (!(u1 > u0 && v1 > v0)) {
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
        auto U = uniqueSorted(std::move(rawU));
        auto V = uniqueSorted(std::move(rawV));
        if (s->kind == StepSurface::Kind::BSpline) {
            if (!splineGrid(*s, U, V)) return false;
            const u64 patches = u64(U.size() - 1) * (V.size() - 1);
            if (!expansion.grow(cells, cells.size() + patches) ||
                !expansion.take(patches * (4 * sizeof(RawEdgeRef) + 2 * sizeof(SegRec) + sizeof(Vec3d))))
                return ev.fail("insufficient memory for spline grid");
        }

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
        const u32 ea = segs[eid].a, eb = segs[eid].b;
        const std::array<Vec3d, 4> C{vPos[ea], vPos[ea] + segs[eid].ha, vPos[eb] + segs[eid].hb, vPos[eb]};
        auto evaluate = [&](f64 t, Vec3d& q) {
            if (meta.source != EdgeCurveMeta::Source::None) return meta.evaluate(t, q);
            q = ev.fromMm(C[0] + (C[3] - C[0]) * t);
            return true;
        };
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
            if (!ev.closestOnRange(evaluate, tMin, tMax, P, t, meta.curve)) return false;
            const f64 fraction = (t - meta.a) / (meta.b - meta.a);
            if (fraction > 1e-8 && fraction < 1.0 - 1e-8) {
                Vec3d ft{};
                if (!evaluate(t, ft)) return ev.fail("invalid rational evaluation");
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
            if (!fitCubic(evaluate, cuts[i].t, cuts[i + 1].t, cp)) return false;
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
            for (const auto& ref : l) segUsed[ref.edge] |= c.surf->kind == StepSurface::Kind::BSpline ? 2u : 1u;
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
        // The adaptive spline grid has already resolved these shared chords.
        if (segUsed[si] & 2u) {
            ss.ha = (vPos[sr.b] - vPos[sr.a]) * (1.0 / 3.0);
            ss.hb = ss.ha * -1.0;
        } else {
            ss.ha = sr.ha;
            ss.hb = sr.hb;
        }
        ss.sequence = sr.seqId;
        cage.segments.push_back(std::move(ss));
        SplineSequence seq{};
        seq.id = sr.seqId;
        seq.closed = false;
        seq.first = na;
        seq.segments = {ns};
        cage.sequences.push_back(std::move(seq));
    }


    std::unordered_map<std::string, u32> canonical;

    for (size_t ci = 0; ci < cells.size(); ++ci) {
        const auto& cell = cells[ci];
        cage_resolver::ResolvedCell fill{};
        fill.id = static_cast<u32>(ci);
        fill.planar = cell.surf->kind == StepSurface::Kind::Plane || cell.surf->kind == StepSurface::Kind::BSpline;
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
            if (!fill.planar && !key) {
                Vec2d uv{};
                if (!cell.surf->inverse(ev.fromMm(P), ev.tolerance, uv, ev.error)) return false;
                Vec3d proj{};
                if (!cell.surf->evaluate(uv.x, uv.y, proj)) return ev.fail("invalid rational evaluation");
                P = ev.mm(proj);
            }
            u32 vid;
            if (!appendPoint(P, vid)) return false;
            vmap.push_back(vid);
            if (key) canonical.emplace(*key, vid);
        }

        if (cell.hasDomain && !vmap.empty()) {
            const f64 u0 = cell.domain[0], u1 = cell.domain[1], v0 = cell.domain[2], v1 = cell.domain[3];
            const Vec3d origin = posD[vmap[0]];
            f64 span = 0.0;
            for (u32 id : vmap) span = std::max(span, length(posD[id] - origin));
            const f64 tolerance = surfaceError(span);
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
                    if (bestDist > tolerance) {
                        return ev.fail("surface interior cannot be tessellated with a bounded error");
                    }
                }
            }
        }

        if (raw.indices.size() > UINT32_MAX - indices.size()) return ev.fail("triangle index overflow");
        for (u32 idx : raw.indices) indices.push_back(vmap[idx]);
    }
    if (indices.empty()) return ev.fail("empty surface mesh");
    part.vertices.reserve(posD.size() * 3);
    for (const auto& p : posD) {
        part.vertices.push_back(static_cast<f32>(p.x));
        part.vertices.push_back(static_cast<f32>(p.y));
        part.vertices.push_back(static_cast<f32>(p.z));
    }
    return true;
}

enum class ItemKind : u8 { Other, Face, Shell, Part };

ItemKind itemKind(const StepEntity& e) {
    for (const auto& c : e.components) {
        const auto& t = c.type;
        if (t == "MANIFOLD_SOLID_BREP" || t == "BREP_WITH_VOIDS" || t == "FACETED_BREP" ||
            t == "SHELL_BASED_SURFACE_MODEL" || t == "FACE_BASED_SURFACE_MODEL" ||
            t == "TESSELLATED_SOLID") return ItemKind::Part;
        if (t == "CLOSED_SHELL" || t == "OPEN_SHELL" || t == "CONNECTED_FACE_SET" ||
            t == "TESSELLATED_SHELL") return ItemKind::Shell;
        if (t == "ADVANCED_FACE" || t == "FACE_SURFACE" || t == "FACE" ||
            t == "TRIANGULATED_FACE") return ItemKind::Face;
    }
    return ItemKind::Other;
}

struct Geometry {
    StepEvaluator& ev;
    ParsedStepScene& scene;
    ExpansionBudget expansion{};
    std::unordered_map<u64, u32> prototype{};
    std::unordered_set<u64> consumed{};

    bool emit(std::string name, std::span<const FaceRef> faces) {
        if (scene.parts.size() >= UINT32_MAX) return ev.fail("part index overflow");
        if (name.empty() || name == "NONE") name = "STEP part " + std::to_string(scene.parts.size() + 1);
        auto& part = scene.parts.emplace_back();
        part.name = std::move(name);
        return buildPart(ev, expansion, faces, part);
    }

    bool collect(const StepEntity& root, ItemKind level, bool reverse, std::vector<FaceRef>& faces) {
        consumed.insert(root.id);
        if (level == ItemKind::Face) {
            faces.push_back({root.id, reverse});
            return true;
        }
        if (level == ItemKind::Other) return ev.fail("invalid shape item");
        auto add = [&](const StepVal& r) {
            if (r.kind != StepVal::Kind::Ref) return ev.fail("invalid shape reference");
            const auto* child = ev.findEnt(r.ref);
            bool flipped = reverse;
            if (const auto* shell = child->part("ORIENTED_CLOSED_SHELL")) {
                bool forward = true;
                if (shell->size() < 4 || (*shell)[2].kind != StepVal::Kind::Ref ||
                    !ev.readTruth((*shell)[3], forward)) return ev.fail("invalid ORIENTED_CLOSED_SHELL");
                flipped ^= !forward;
                child = ev.findEnt((*shell)[2].ref);
            }
            // A part contains shells or faces. A shell can only contain faces.
            const auto kind = itemKind(*child);
            if (kind >= level) return ev.fail("cyclic or invalid shape hierarchy");
            return collect(*child, kind, flipped, faces);
        };
        const auto* body = root.part("MANIFOLD_SOLID_BREP");
        const auto args = body ? *body : root.components.front().args;
        if (args.size() < 2) return ev.fail("invalid shape body");
        if (args[1].kind == StepVal::Kind::List) {
            for (const auto& r : args[1].list) if (!add(r)) return false;
        } else if (!add(args[1])) return false;
        if (const auto* voids = root.part("BREP_WITH_VOIDS")) {
            if (voids->empty() || voids->back().kind != StepVal::Kind::List) return ev.fail("invalid void shells");
            for (const auto& r : voids->back().list) if (!add(r)) return false;
        }
        return true;
    }

    bool ensurePart(const StepEntity& e, std::string_view label = {}) {
        if (prototype.contains(e.id)) return true;
        std::vector<FaceRef> faces;
        if (!collect(e, itemKind(e), false, faces)) return false;
        const auto& name = e.name();
        if (!emit(name.empty() || name == "NONE" ? std::string(label) : name, faces)) return false;
        prototype.emplace(e.id, static_cast<u32>(scene.parts.size() - 1));
        return true;
    }

    bool independentParts() {
        std::vector<FaceRef> loose;
        for (auto level : {ItemKind::Part, ItemKind::Shell, ItemKind::Face}) {
            for (u64 id : ev.entityOrder) {
                const auto& e = ev.entities.at(id);
                if (itemKind(e) != level || consumed.contains(id)) continue;
                if (level == ItemKind::Face) loose.push_back({id, false});
                else if (!ensurePart(e)) return false;
            }
        }
        if (!loose.empty() && !emit({}, loose)) return false;
        return !scene.parts.empty() || ev.fail("no supported B-rep solids or surface shells");
    }
};

bool readUnits(StepEvaluator& ev) {
    const StepEntity* standalone = nullptr;
    bool ambiguous = false, found = false;
    for (u64 id : ev.entityOrder) {
        const auto& e = ev.entities.at(id);
        if (e.part("LENGTH_UNIT")) {
            ambiguous |= standalone != nullptr;
            standalone = &e;
        }
        const auto* args = e.part("GLOBAL_UNIT_ASSIGNED_CONTEXT");
        if (!args) continue;
        if (args->empty() || args->front().kind != StepVal::Kind::List) return ev.fail("ambiguous length units");
        const StepVal* unit = nullptr;
        for (const auto& ref : args->front().list) {
            if (!ev.hasComp(ref, "LENGTH_UNIT")) continue;
            if (unit) return ev.fail("ambiguous length units");
            unit = &ref;
        }
        if (!unit) return ev.fail("ambiguous length units");
        f64 scale;
        if (!ev.unitScale(*unit, scale)) return false;
        if (found && scale != ev.scale) return ev.fail("mixed representation units need explicit conversion");
        ev.scale = scale;
        found = true;
    }
    if (!found && !standalone) {
        // A bare AP242 coordinate table has no model context. Frame uses mm
        // for such tessellations. Never infer units for surfaces or placements.
        bool triangles = false;
        for (u64 id : ev.entityOrder) {
            const auto& e = ev.entities.at(id);
            if (e.part("TRIANGULATED_FACE")) triangles = true;
            else if (e.part("GEOMETRIC_REPRESENTATION_CONTEXT") || e.part("MAPPED_ITEM") ||
                     e.part("ITEM_DEFINED_TRANSFORMATION") || itemKind(e) == ItemKind::Face)
                return ev.fail("missing length units");
        }
        if (!triangles) return ev.fail("missing length units");
    } else if (!found) {
        if (!standalone || ambiguous) return ev.fail("missing or ambiguous length units");
        if (!ev.unitScale(reference(standalone->id), ev.scale)) return false;
    }
    ev.tolerance = 0.001 / ev.scale;
    return true;
}

bool isGeometricShapeRep(const StepEntity& rep) {
    return rep.part("SHAPE_REPRESENTATION") ||
           rep.part("ADVANCED_BREP_SHAPE_REPRESENTATION") ||
           rep.part("MANIFOLD_SURFACE_SHAPE_REPRESENTATION") ||
           rep.part("FACETED_BREP_SHAPE_REPRESENTATION") ||
           rep.part("GEOMETRICALLY_BOUNDED_SURFACE_SHAPE_REPRESENTATION") ||
           rep.part("GEOMETRICALLY_BOUNDED_WIREFRAME_SHAPE_REPRESENTATION") ||
           rep.part("TESSELLATED_SHAPE_REPRESENTATION") ||
           rep.part("CSG_SHAPE_REPRESENTATION");
}

bool isDraughtingOrPresentationRep(const StepEntity& rep) {
    return rep.part("DRAUGHTING_MODEL") ||
           rep.part("MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION") ||
           rep.part("PRESENTATION_REPRESENTATION") ||
           rep.part("PRESENTATION_VIEW") ||
           rep.part("DEFINITIONAL_REPRESENTATION");
}

std::span<const StepVal> repItems(const StepEntity& e) {
    const auto* rep = e.part("REPRESENTATION");
    const auto args = rep ? *rep : e.components.front().args;
    return args.size() > 1 ? args[1].list : std::span<const StepVal>{};
}

Mat4d matrix(const Placement& pl) {
    Mat4d m = Mat4d::identity();
    m.m[0]  = pl.x.x; m.m[1]  = pl.x.y; m.m[2]  = pl.x.z;
    m.m[4]  = pl.y.x; m.m[5]  = pl.y.y; m.m[6]  = pl.y.z;
    m.m[8]  = pl.z.x; m.m[9]  = pl.z.y; m.m[10] = pl.z.z;
    m.m[12] = pl.origin.x; m.m[13] = pl.origin.y; m.m[14] = pl.origin.z;
    return m;
}

bool targetTransform(StepEvaluator& ev, const StepVal& target, Mat4d& m) {
    Placement p{};
    if (ev.hasComp(target, "AXIS2_PLACEMENT_3D")) {
        if (!ev.readPlacement(target, p)) return false;
    } else {
        const auto* item = ev.findEnt(target.ref);
        if (!item) return ev.fail("invalid transformation");
        const auto* op = item->part("CARTESIAN_TRANSFORMATION_OPERATOR_3D");
        const auto* nonUniform = item->part("CARTESIAN_TRANSFORMATION_OPERATOR_3D_NON_UNIFORM");
        if (!op && !nonUniform) return ev.fail("unsupported transformation");
        std::span<const StepVal> axes, third, scales;
        if (const auto* base = item->part("CARTESIAN_TRANSFORMATION_OPERATOR")) {
            axes = *base;
            if (op) third = *op;
            if (nonUniform) scales = *nonUniform;
        } else {
            const auto args = nonUniform ? *nonUniform : *op;
            const size_t off = args.size() > 1 && args[1].kind == StepVal::Kind::Str ? 2 : 1;
            if (args.size() < off + 3) return ev.fail("invalid transformation");
            axes = args.subspan(off);
            if (axes.size() > 4) third = axes.subspan(4, 1);
            if (nonUniform && axes.size() > 5) scales = axes.subspan(5);
        }
        if (axes.size() < 3 || !ev.readPoint(axes[2], p.origin)) return ev.fail("invalid transformation origin");
        p.x = {1, 0, 0};
        if (axes[0].kind != StepVal::Kind::Null && !ev.readDirection(axes[0], p.x)) return false;
        if (axes[1].kind != StepVal::Kind::Null) {
            if (!ev.readDirection(axes[1], p.y)) return false;
        } else {
            p.y = cross(std::abs(p.x.z) < 0.8 ? Vec3d{0, 0, 1} : Vec3d{0, 1, 0}, p.x);
        }
        if (!ev.unitVec(p.y - p.x * dot(p.y, p.x), p.y)) return false;
        p.z = cross(p.x, p.y);
        if (!third.empty() && third[0].kind != StepVal::Kind::Null) {
            Vec3d normal{};
            if (!ev.readDirection(third[0], normal)) return false;
            const f64 sign = dot(p.z, normal);
            if (sign == 0) return ev.fail("singular transformation");
            if (sign < 0) p.z = p.z * -1.0;
        }
        auto scale = [&](std::span<const StepVal> values, size_t i, f64& k) {
            return i >= values.size() || values[i].kind == StepVal::Kind::Null ||
                   (ev.readNum(values[i], k) && k != 0.0) || ev.fail("invalid transformation scale");
        };
        f64 x = 1.0;
        if (!scale(axes, 3, x)) return false;
        f64 y = x, z = x;
        if (!scale(scales, 0, y) || !scale(scales, 1, z)) return false;
        p.x = p.x * x;
        p.y = p.y * y;
        p.z = p.z * z;
    }
    m = matrix(p);
    return true;
}

struct Representation {
    struct Child { u64 id; Mat4d transform; std::string_view name; };
    std::vector<Child> children;
    std::vector<u64> items;
    std::string_view name;
    size_t parents = 0, count = 0;
};

bool evaluateScene(Geometry& geometry) {
    auto& ev = geometry.ev;
    auto& out = geometry.scene;
    const auto& order = ev.entityOrder;
    bool placed = false;
    std::unordered_set<u64> unmapped;
    for (u64 id : order) {
        const auto& e = ev.entities.at(id);
        if (e.part("MAPPED_ITEM")) unmapped.insert(id);
        if (e.part("REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION")) placed = true;
    }
    if (unmapped.empty() && !placed) return geometry.independentParts();

    std::unordered_map<u64, Representation> reps;
    for (u64 id : order) {
        const auto& e = ev.entities.at(id);
        if (isGeometricShapeRep(e)) reps[id].name = e.name();
        else if (isDraughtingOrPresentationRep(e)) {
            for (const auto& r : repItems(e)) if (ev.hasComp(r, "MAPPED_ITEM"))
                return ev.fail("mapped assemblies in draughting views are unsupported");
        }
    }
    auto itemAt = [&](const StepEntity* e, size_t i) -> const StepEntity* {
        if (!e) return nullptr;
        const auto args = e->components.front().args;
        return i < args.size() && args[i].kind == StepVal::Kind::Ref ? ev.findEnt(args[i].ref) : nullptr;
    };
    auto itemName = [](const StepEntity& e) -> std::string_view {
        const auto args = e.components.front().args;
        return args.size() > 1 && !args[1].str.empty() ? args[1].str : e.name();
    };

    // Product metadata determines which side of a relationship is the parent.
    std::unordered_map<u64, u64> productRep;
    for (u64 id : order) {
        const auto& e = ev.entities.at(id);
        if (!e.part("SHAPE_DEFINITION_REPRESENTATION")) continue;
        const auto* rep = itemAt(&e, 1);
        const auto* shape = itemAt(&e, 0);
        if (!rep || !reps.contains(rep->id) || !shape || !shape->part("PRODUCT_DEFINITION_SHAPE")) continue;
        const auto* def = itemAt(shape, 2);
        if (!def) continue;
        productRep[def->id] = rep->id;
        if (const auto* product = itemAt(itemAt(def, 2), 2); product && product->part("PRODUCT")) {
            const auto name = itemName(*product);
            if (!name.empty() && name != "NONE") reps.at(rep->id).name = name;
        }
    }
    struct Usage { u64 parent, child; std::string_view name; };
    std::unordered_map<u64, Usage> usage;
    for (u64 id : order) {
        const auto& e = ev.entities.at(id);
        if (!e.part("CONTEXT_DEPENDENT_SHAPE_REPRESENTATION")) continue;
        const auto* rel = itemAt(&e, 0);
        const auto* link = itemAt(itemAt(&e, 1), 2);
        if (!rel || !link || !link->part("NEXT_ASSEMBLY_USAGE_OCCURRENCE")) continue;
        const auto* from = itemAt(link, 3);
        const auto* to = itemAt(link, 4);
        if (from && to && productRep.contains(from->id) && productRep.contains(to->id))
            usage[rel->id] = {productRep.at(from->id), productRep.at(to->id), itemName(*link)};
    }

    bool needsInstances = !unmapped.empty();
    auto connect = [&](u64 parent, u64 child, const StepVal& origin, const StepVal& target, std::string_view name) {
        Placement source{};
        Mat4d dest{}, inverse{};
        if (!ev.readPlacement(origin, source) || !targetTransform(ev, target, dest) ||
            !Mat4d::tryInverseAffine(matrix(source), inverse)) return ev.fail("invalid assembly placement");
        const auto transform = Mat4d::mulAffine(dest, inverse);
        if (!transform.invertible()) return ev.fail("singular assembly placement");
        reps.at(parent).children.push_back({child, transform, name == "NONE" ? std::string_view{} : name});
        if (++reps.at(child).parents > 1 || !std::ranges::equal(transform.m, Mat4d::identity().m)) needsInstances = true;
        return true;
    };
    for (u64 id : order) {
        if (!reps.contains(id)) continue;
        for (const auto& r : repItems(ev.entities.at(id))) {
            if (r.kind != StepVal::Kind::Ref) continue;
            const auto& item = ev.entities.at(r.ref);
            if (const auto* map = item.part("MAPPED_ITEM")) {
                const size_t off = item.components.size() == 1 ? 1 : 0;
                if (map->size() < off + 2) return ev.fail("invalid mapped assemblies");
                const auto* def = ev.getArgs((*map)[off], "REPRESENTATION_MAP");
                if (!def || def->size() < 2 || (*def)[1].kind != StepVal::Kind::Ref || !reps.contains((*def)[1].ref))
                    return ev.fail("invalid mapped assemblies");
                if (!connect(id, (*def)[1].ref, (*def)[0], (*map)[off + 1], item.name())) return false;
                unmapped.erase(item.id);
            } else if (itemKind(item) != ItemKind::Other) reps.at(id).items.push_back(item.id);
        }
    }
    if (!unmapped.empty()) return ev.fail("mapped assemblies require a geometric representation");

    auto includes = [&](u64 id, const StepVal& r) {
        for (const auto& item : repItems(ev.entities.at(id)))
            if (item.kind == StepVal::Kind::Ref && item.ref == r.ref) return true;
        return false;
    };
    std::vector<std::pair<u64, u64>> wrappers;
    for (u64 id : order) {
        const auto& e = ev.entities.at(id);
        const auto* placement = e.part("REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION");
        const auto* args = e.part("REPRESENTATION_RELATIONSHIP");
        if (!args) args = placement ? placement : e.part("SHAPE_REPRESENTATION_RELATIONSHIP");
        if (!args || args->size() < 4) continue;
        u64 parent = (*args)[3].ref, child = (*args)[2].ref;
        if (!reps.contains(parent) || !reps.contains(child)) continue;
        if (!placement) { wrappers.emplace_back(parent, child); continue; }
        if (placement->empty()) return ev.fail("invalid assembly transformation");
        const auto* op = ev.getArgs(placement->back(), "ITEM_DEFINED_TRANSFORMATION");
        if (!op || op->size() < 4) return ev.fail("invalid assembly transformation");
        const StepVal* from = &(*op)[2];
        const StepVal* to = &(*op)[3];
        std::string_view name;
        if (auto it = usage.find(id); it != usage.end()) {
            parent = it->second.parent;
            child = it->second.child;
            name = it->second.name;
            if (includes(parent, *from) && !includes(parent, *to) && includes(child, *to)) std::swap(from, to);
        } else if (includes(child, *to) && !includes(parent, *to)) std::swap(parent, child);
        if (!connect(parent, child, *from, *to, name)) return false;
    }
    for (auto [parent, child] : wrappers) {
        if (reps.at(parent).items.empty() == reps.at(child).items.empty()) continue;
        if (!reps.at(parent).items.empty()) std::swap(parent, child);
        reps.at(parent).children.push_back({child, Mat4d::identity(), {}});
        ++reps.at(child).parents;
    }

    // Check all components before expansion and size the actual occurrence list.
    std::vector<u64> sorted;
    for (u64 id : order) if (reps.contains(id) && !reps.at(id).parents) sorted.push_back(id);
    const size_t roots = sorted.size();
    for (size_t i = 0; i < sorted.size(); ++i) {
        for (const auto& edge : reps.at(sorted[i]).children)
            if (!--reps.at(edge.id).parents) sorted.push_back(edge.id);
    }
    if (sorted.size() != reps.size()) return ev.fail("cyclic assembly representation");
    if (!needsInstances) return geometry.independentParts();
    for (auto it = sorted.rbegin(); it != sorted.rend(); ++it) {
        auto& rep = reps.at(*it);
        rep.count = rep.items.size();
        for (const auto& edge : rep.children) {
            const size_t n = reps.at(edge.id).count;
            if (rep.count > UINT32_MAX || n > UINT32_MAX - rep.count) return ev.fail("assembly instance count overflow");
            rep.count += n;
        }
    }
    size_t count = 0;
    for (size_t i = 0; i < roots; ++i) {
        const size_t n = reps.at(sorted[i]).count;
        if (n > UINT32_MAX - count) return ev.fail("assembly instance count overflow");
        count += n;
    }
    if (!count) return ev.fail("assembly contains no supported geometry");
    if (count > out.instances.max_size() || !geometry.expansion.take(static_cast<u64>(count) * sizeof(StepInstance)))
        return ev.fail("insufficient memory for assembly");
    out.instances.reserve(count);

    struct Visit { u64 id; Mat4d world; std::string_view name; };
    std::vector<Visit> stack;
    for (size_t i = 0; i < roots; ++i) {
        stack.push_back({sorted[i], Mat4d::identity(), {}});
        while (!stack.empty()) {
            const auto [id, world, label] = stack.back();
            stack.pop_back();
            const auto& rep = reps.at(id);
            if (!rep.items.empty()) {
                // Conjugate the STEP Z-up placement by the Frame Y-up basis once per occurrence.
                Mat4d local = matrix({ev.mm(world.translationVec()),
                                      {world.m[0], world.m[2], -world.m[1]},
                                      {world.m[8], world.m[10], -world.m[9]},
                                      {-world.m[4], -world.m[6], world.m[5]}});
                if (!local.invertible()) return ev.fail("invalid assembly world transform");
                for (u64 item : rep.items) {
                    if (!geometry.ensurePart(ev.entities.at(item), rep.name)) return false;
                    const auto part = geometry.prototype.at(item);
                    const auto name = label.empty() || rep.items.size() != 1 ? std::string_view(out.parts[part].name) : label;
                    out.instances.push_back({part, std::string(name), local});
                }
            }
            for (auto it = rep.children.rbegin(); it != rep.children.rend(); ++it) {
                if (reps.at(it->id).count)
                    stack.push_back({it->id, Mat4d::mulAffine(world, it->transform), it->name});
            }
        }
    }
    return true;
}

} // namespace

bool parseStepWeb(std::span<const u8> bytes, ParsedStepScene& out, std::string* outError) {
    out = {};
    if (outError) outError->clear();
    Document doc;
    if (!readDocument(bytes, doc, outError)) return false;
    StepEvaluator ev{doc.entities, doc.entityOrder};
    ParsedStepScene scene;
    Geometry geometry{ev, scene};
    if (!readUnits(ev) || !evaluateScene(geometry)) {
        if (outError) *outError = ev.error.empty() ? "STEP: invalid shape" : std::move(ev.error);
        return false;
    }
    out = std::move(scene);
    return true;
}

} // namespace frame::io
