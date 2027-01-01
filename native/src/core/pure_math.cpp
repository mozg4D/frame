#include "core/pure_math.hpp"
#include "core/rounding.hpp"
#include "core/decimal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace frame {

namespace {

// Overflow-safe N-argument hypot.
f64 safeHypot(std::span<const f64> args) {
    f64 maxAbs = 0.0;
    for (f64 v : args) {
        if (!std::isfinite(v)) return std::numeric_limits<f64>::quiet_NaN();
        maxAbs = std::max(maxAbs, std::abs(v));
    }
    if (maxAbs == 0.0) return 0.0;
    f64 sumSq = 0.0;
    for (f64 v : args) {
        const f64 s = v / maxAbs;
        sumSq += s * s;
    }
    return maxAbs * std::sqrt(sumSq);
}

bool evalConstant(std::string_view name, f64& out) {
    if (name == "pi")  { out = kPiD; return true; }
    if (name == "e")   { out = 2.71828182845904523536; return true; }
    if (name == "tau") { out = 2.0 * kPiD; return true; }
    if (name == "phi") { out = 1.61803398874989484820; return true; }
    return false;
}

bool evalFunction(std::string_view name, std::span<const f64> args, f64& out, bool formula) {
    const size_t n = args.size();
    auto check1 = [&]() -> bool { return n == 1u; };
    auto check2 = [&]() -> bool { return n == 2u; };
    f64 r = 0.0;
    if (formula && name != "abs" && name != "sqrt" && name != "sin" && name != "cos" && name != "tan" &&
        name != "ceil" && name != "floor" && name != "clamp" && name != "lerp" &&
        !(check2() && (name == "min" || name == "max"))) return false;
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
    else if (name == "round" && check1()) r = roundTiesUp(args[0]);
    else if (name == "trunc" && check1()) r = std::trunc(args[0]);
    else if (name == "sign"  && check1()) r = (args[0] > 0.0) ? 1.0 : (args[0] < 0.0 ? -1.0 : args[0]);
    else if (name == "pow"   && check2()) r = std::pow(args[0], args[1]);
    else if (name == "rad"   && check1()) r = args[0] * (kPiD / 180.0);
    else if (name == "deg"   && check1()) r = args[0] * (180.0 / kPiD);
    else if (name == "clamp" && n == 3u) {
        const bool swap = formula && args[2] < args[1];
        r = std::max(args[swap ? 2 : 1], std::min(args[swap ? 1 : 2], args[0]));
    }
    else if (formula && name == "lerp" && n == 3u) r = args[0] + (args[1] - args[0]) * args[2];
    else if (name == "min"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::min(r, args[k]); }
    else if (name == "max"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::max(r, args[k]); }
    else if (name == "hypot") r = safeHypot(args);
    else return false;
    if (!std::isfinite(r)) return false;
    out = r;
    return true;
}

bool expressionText(std::string_view input, std::string& out) {
    out.reserve(input.size());
    for (size_t i = 0; i < input.size();) {
        u32 cp = static_cast<u8>(input[i++]);
        if (cp >= 128) {
            // All supported non-ASCII characters occupy two or three bytes.
            if (cp < 0xc2 || cp >= 0xf0) return false;
            const unsigned extra = cp < 0xe0 ? 1 : 2;
            if (extra > input.size() - i) return false;
            cp &= extra == 1 ? 31 : 15;
            for (unsigned j = 0; j < extra; ++j) {
                const u8 b = static_cast<u8>(input[i++]);
                if ((b & 0xc0) != 0x80) return false;
                cp = (cp << 6) | (b & 63);
            }
            if (extra == 2 && cp < 0x800) return false;
            if (cp >= 0xff01 && cp <= 0xff5e) cp -= 0xfee0;  // fullwidth ASCII
            else if (cp >= 0x660 && cp <= 0x669) cp = '0' + cp - 0x660;
            else if (cp >= 0x6f0 && cp <= 0x6f9) cp = '0' + cp - 0x6f0;
            else if (cp == 0x3c0) { out += "pi"; continue; }
            else if (cp == 0x2212 || cp == 0x2013 || cp == 0x2014) cp = '-';
            else if (cp == 0xd7) cp = '*';
            else if (cp == 0xf7) cp = '/';
            else if (cp == 0xa0 || cp == 0x3000) cp = ' ';
            else return false;
        }
        if (cp >= 'A' && cp <= 'Z') cp += 'a' - 'A';
        out.push_back(static_cast<char>(cp));
    }
    return true;
}

int precedence(char op, bool formula) {
    switch (op) {
    case '+': case '-': return 1;
    case '*': case '/': case '%': return 2;
    case '~': return formula ? 5 : 3;  // saved formulas bind unary signs before powers
    case '^': return 4;
    default: return 0;
    }
}

} // namespace

bool parseFiniteExpression(std::string_view input, f64& outValue, const FormulaVariables* variables) {
    const bool formula = variables != nullptr;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    while (!input.empty() && space(input.front())) input.remove_prefix(1);
    while (!input.empty() && space(input.back())) input.remove_suffix(1);
    if (input.empty()) return false;
    // The usual scalar field needs neither a copy nor an operator stack.
    if (digit(input.front()) || input.front() == '-' || input.front() == '.') {
        f64 value;
        const char* end = input.data() + input.size();
        if (readFiniteDecimal(input.data(), end, value) == end) { outValue = value; return true; }
    }
    std::string text;
    if (formula) text.assign(input);
    else if (!expressionText(input, text)) return false;
    size_t at = 0;
    auto skipSpace = [&] { while (space(text[at])) ++at; };
    skipSpace();
    if (!formula && text[at] == '=') ++at;

    // Reduce in input order. Only open parentheses, pending powers and
    // function arguments need storage, regardless of the number of terms.
    struct Group { std::string_view name; size_t first; };
    std::vector<Group> groups;
    std::vector<char> ops;
    std::vector<f64> values;
    auto reduce = [&](int level) {
        while (!ops.empty() && precedence(ops.back(), formula) >= level) {
            const char op = ops.back();
            ops.pop_back();
            if (op == '~') { values.back() = -values.back(); continue; }
            const f64 rhs = values.back();
            values.pop_back();
            auto& lhs = values.back();
            switch (op) {
            case '+': lhs += rhs; break;
            case '-': lhs -= rhs; break;
            case '*': lhs *= rhs; break;
            case '/': if (rhs == 0) return false; lhs /= rhs; break;
            case '%': if (rhs == 0) return false; lhs = std::fmod(lhs, rhs); break;
            case '^': lhs = std::pow(lhs, rhs); break;
            default: return false;
            }
            if (!std::isfinite(lhs)) return false;
        }
        return true;
    };

    bool operand = true;
    while (at < text.size()) {
        char c = text[at++];
        if (space(c)) continue;
        if (operand) {
            if (c == '+') continue;
            if (c == '-') { ops.push_back('~'); continue; }
            f64 value;
            if (digit(c) || c == '.') {
                if (!formula && digit(c) && (groups.empty() || groups.back().name.empty())) {
                    size_t j = at;
                    while (digit(text[j])) ++j;
                    if (text[j] == ',' && digit(text[j + 1])) text[j] = '.';
                }
                const auto next = readFiniteDecimal(text.data() + at - 1, text.data() + text.size(), value);
                if (!next) return false;
                at = static_cast<size_t>(next - text.data());
            } else {
                std::string_view name;
                if (c != '(') {
                    auto letter = [&](char x) { return (x >= 'a' && x <= 'z') || (formula && x >= 'A' && x <= 'Z') || x == '_'; };
                    if (!letter(c)) return false;
                    const size_t start = at - 1;
                    while (letter(text[at]) || digit(text[at]) || (formula && text[at] == '.')) ++at;
                    name = std::string_view(text).substr(start, at - start);
                    skipSpace();
                    if (text[at] != '(') {
                        if (variables) {
                            const auto it = variables->find(std::string(name));
                            if (it == variables->end() || !std::isfinite(it->second)) return false;
                            value = it->second;
                        } else if (!evalConstant(name, value)) return false;
                        values.push_back(value);
                        operand = false;
                        continue;
                    }
                    ++at;
                }
                skipSpace();
                if (text[at] != ')') {
                    groups.push_back({name, values.size()});
                    ops.push_back('(');
                    continue;
                }
                if (!evalFunction(name, {}, value, formula)) return false;
                ++at;
            }
            values.push_back(value);
            operand = false;
        } else if (c == ')' || c == ',') {
            if (groups.empty() || !reduce(1)) return false;
            const auto [name, first] = groups.back();
            if (c == ',') {
                if (name.empty()) return false;
                operand = true;
                continue;
            }
            if (!name.empty()) {
                f64 result;
                if (!evalFunction(name, std::span<const f64>(values).subspan(first), result, formula)) return false;
                values.resize(first);
                values.push_back(result);
            }
            groups.pop_back();
            ops.pop_back();
        } else {
            if (formula && c == '%') return false;
            if (!formula && c == '*' && text[at] == '*') { c = '^'; ++at; }
            const int level = precedence(c, formula);
            if (!level || c == '~' || !reduce(level + (c == '^'))) return false;
            ops.push_back(c);
            operand = true;
        }
    }
    if (operand || !groups.empty() || !reduce(1) || values.size() != 1) return false;
    outValue = values.front();
    return true;
}

f64 numericRoundoffTolerance(std::span<const f64> values) {
    f64 scale = 0.0;
    for (f64 v : values) {
        if (std::isfinite(v)) scale = std::max(scale, std::abs(v));
    }
    return std::numeric_limits<f64>::epsilon() * 16.0 * scale;
}

namespace {

bool safeUnit(Vec3d v, Vec3d& unit, f64& len, f64 minLen = 0.0) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
    const f64 m = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
    if (!(m > 0.0)) return false;
    const f64 invM = 1.0 / m;
    const Vec3d s{v.x * invM, v.y * invM, v.z * invM};
    const f64 sl = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
    if (!(sl > 0.0) || !std::isfinite(sl)) return false;
    len = m * sl;
    if (minLen > 0.0 && !(len > minLen)) return false;
    unit = s * (1.0 / sl);
    return true;
}

} // namespace

void preservePivotTranslation(Mat4d& frame, const Mat4d& original, Vec3d pivot) {
    // Solve t' + Bp = t + Ap without subtracting absolute pivot positions.
    if (pivot.x == 0.0 && pivot.y == 0.0 && pivot.z == 0.0) {
        frame.m[12] = original.m[12];
        frame.m[13] = original.m[13];
        frame.m[14] = original.m[14];
        return;
    }
    for (unsigned i = 0; i < 3; ++i) {
        const f64 shift = (original.m[i]     - frame.m[i])     * pivot.x +
                          (original.m[4 + i] - frame.m[4 + i]) * pivot.y +
                          (original.m[8 + i] - frame.m[8 + i]) * pivot.z;
        const f64 t = original.m[12 + i];
        frame.m[12 + i] = shift == 0. ? t : t + shift;
    }
}

Mat4d orientTargetWorldFrame(const Mat4d& world,
                             const Mat4d& localPivot,
                             bool hasGoal,
                             Vec3d goal,
                             bool isCamera) {
    Mat4d constrainedW = world;
    constrainedW.m[12] = 0.0;
    constrainedW.m[13] = 0.0;
    constrainedW.m[14] = 0.0;
    const Vec3d pivot = localPivot.translationVec();
    if (hasGoal) {
        const Vec3d toAim = (goal - world.translationVec()) - world.transformVector(pivot);
        Vec3d dstX{}, curX{};
        f64 dist = 0.0, curLen = 0.0;
        bool hasCurX = false;
        if (isCamera) {
            // Unify Camera aim axis with the polar optical frame used by horizon leveling
            // and viewport sync (B-04 / B-15), preserving sign on reflected cameras (det < 0).
            const Mat4d initPivotW = Mat4d::mulAffine(constrainedW, localPivot);
            f64 maxAbs = 0.0;
            const int idx[9] = {0, 1, 2, 4, 5, 6, 8, 9, 10};
            for (int k : idx) maxAbs = std::max(maxAbs, std::abs(initPivotW.m[k]));
            if (maxAbs > 0.0 && std::isfinite(maxAbs)) {
                const f64 invM = 1.0 / maxAbs;
                const Vec3d c0{initPivotW.m[0] * invM, initPivotW.m[1] * invM, initPivotW.m[2] * invM};
                const Vec3d c1{initPivotW.m[4] * invM, initPivotW.m[5] * invM, initPivotW.m[6] * invM};
                const Vec3d c2{initPivotW.m[8] * invM, initPivotW.m[9] * invM, initPivotW.m[10] * invM};
                const f64 sDet = dot(c0, cross(c1, c2));
                if (std::isfinite(sDet) && std::abs(sDet) > 1e-100) {
                    const Mat4d rig0 = Mat4d::polarDecomposeBasis(initPivotW);
                    const f64 sgn = (sDet < 0.0) ? -1.0 : 1.0;
                    hasCurX = safeUnit(Vec3d{rig0.m[0] * sgn, rig0.m[1] * sgn, rig0.m[2] * sgn}, curX, curLen);
                }
            }
        }
        if (!hasCurX) {
            hasCurX = safeUnit(world.transformVector({localPivot.m[0], localPivot.m[1], localPivot.m[2]}), curX, curLen);
        }
        if (safeUnit(toAim, dstX, dist, 1e-10) && hasCurX) {
            const Vec3d cr = cross(curX, dstX);
            const f64 sine = length(cr);
            const f64 cosA = std::clamp(dot(curX, dstX), -1.0, 1.0);
            if (cosA < 0.999999999 || sine > 1e-10) {
                Vec3d k{};
                f64 kLen = 0.0;
                bool hasAxis = false;
                if (sine > 1e-10) {
                    k = cr * (1.0 / sine);
                    hasAxis = true;
                } else {
                    const Vec3d ref = std::abs(curX.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
                    hasAxis = safeUnit(cross(curX, ref), k, kLen, 1e-12);
                }
                if (hasAxis) {
                    Mat4d rotDelta = Mat4d::identity();
                    const f64 ang = std::atan2(sine, cosA);
                    const f64 c = std::cos(ang), s = std::sin(ang), oc = 1.0 - c;
                    rotDelta.m[0] = c + k.x * k.x * oc;         rotDelta.m[4] = k.x * k.y * oc - k.z * s; rotDelta.m[8]  = k.x * k.z * oc + k.y * s;
                    rotDelta.m[1] = k.y * k.x * oc + k.z * s;   rotDelta.m[5] = c + k.y * k.y * oc;       rotDelta.m[9]  = k.y * k.z * oc - k.x * s;
                    rotDelta.m[2] = k.z * k.x * oc - k.y * s;   rotDelta.m[6] = k.z * k.y * oc + k.x * s; rotDelta.m[10] = c + k.z * k.z * oc;
                    constrainedW = Mat4d::mulAffine(rotDelta, constrainedW);
                }
            }
        }
    }

    if (isCamera) {
        const Mat4d aimedPivotW = Mat4d::mulAffine(constrainedW, localPivot);
        Mat4d rig = Mat4d::polarDecomposeBasis(aimedPivotW);
        rig.m[12] = 0.0; rig.m[13] = 0.0; rig.m[14] = 0.0;
        const Vec3d rx{rig.m[0], rig.m[1], rig.m[2]};
        const Vec3d oldZ{rig.m[8], rig.m[9], rig.m[10]};
        const Vec3d cx = cross(rx, Vec3d{0.0, 1.0, 0.0});
        const f64 cxLen = length(cx);
        const Vec3d rz = (cxLen > 1e-10)
                             ? ((cx * (1.0 / cxLen)) * (dot(cx, oldZ) < 0.0 ? -1.0 : 1.0))
                             : oldZ;
        const Vec3d ry = normalize(cross(rz, rx));
        Mat4d level = Mat4d::identity();
        level.m[0] = rx.x; level.m[1] = rx.y; level.m[2] = rx.z;
        level.m[4] = ry.x; level.m[5] = ry.y; level.m[6] = ry.z;
        level.m[8] = rz.x; level.m[9] = rz.y; level.m[10] = rz.z;
        const Mat4d levelRot = Mat4d::mulAffine(level, Mat4d::inverseAffine(rig));
        constrainedW = Mat4d::mulAffine(levelRot, constrainedW);
    }

    preservePivotTranslation(constrainedW, world, pivot);
    return constrainedW;
}

f64 projectedChordParameter(f64 t, f64 wa, f64 wb) {
    if (!(t >= 0.0 && t <= 1.0 && wa > 0.0 && wb > 0.0) ||
        !std::isfinite(wa) || !std::isfinite(wb)) return -1.0;
    if (wa == wb || t == 0.0 || t == 1.0) return t;
    const f64 a = t * wa, b = (1.0 - t) * wb;
    return a / (b + a);
}

bool pickProjectedChord(Vec2d cursor, Vec3d a, Vec3d b, bool ortho, f64 radius,
                        f64 limit, ProjectedChordHit& hit) {
    const f64 dx = b.x - a.x, dy = b.y - a.y;
    const f64 x = cursor.x - a.x, y = cursor.y - a.y;
    const f64 length2 = dx * dx + dy * dy;
    const f64 t = length2 == 0.0 ? 0.0 : std::clamp((x * dx + y * dy) / length2, 0.0, 1.0);
    const f64 ex = x - t * dx, ey = y - t * dy;
    if (!(ex * ex + ey * ey <= radius * radius) || !(radius >= 0.0) ||
        !std::isfinite(a.z) || !std::isfinite(b.z)) return false;
    const f64 u = ortho ? t : projectedChordParameter(t, a.z, b.z);
    if (!(u >= 0.0)) return false;
    // The candidate can be several pixels off the ray. Compare it with
    // mesh and curve hits in the camera's depth coordinate.
    const f64 depth = std::lerp(a.z, b.z, u);
    if (!(depth > 0.0 && depth < limit)) return false;
    hit = {u, depth, std::hypot(ex, ey)};
    return true;
}

NavigationHit navigationWinner(f64 mesh, f64 curve, f64 plugin) {
    const auto depth = [](f64 z) {
        return z > 0.0 && std::isfinite(z) ? z : std::numeric_limits<f64>::infinity();
    };
    mesh = depth(mesh);
    curve = depth(curve);
    plugin = depth(plugin);
    if (std::isfinite(curve) && curve <= mesh && curve <= plugin) return NavigationHit::Curve;
    if (std::isfinite(plugin) && plugin <= mesh) return NavigationHit::Plugin;
    return std::isfinite(mesh) ? NavigationHit::Mesh : NavigationHit::Miss;
}

namespace {
bool validPane(Vec2d size) {
    return size.x > 0 && size.y > 0 && std::isfinite(size.x) && std::isfinite(size.y);
}

Vec2d anchoredShift(Vec2d offset, f64 before, f64 after) {
    const f64 delta = before / after - 1;
    return {offset.x / before * delta, offset.y / before * delta};
}

bool changeUv(UvView& view, Vec2d center, f64 scale) {
    if (!(scale > 0) || !std::isfinite(scale) || !std::isfinite(center.x) || !std::isfinite(center.y)) return false;
    view = {center, scale};
    return true;
}
} // namespace

bool UvView::fit(Vec2d lo, Vec2d hi) {
    if (!(lo.x <= hi.x && lo.y <= hi.y)) return false;
    lo = {std::min(0.0, lo.x), std::min(0.0, lo.y)};
    hi = {std::max(1.0, hi.x), std::max(1.0, hi.y)};
    const f64 span = std::max(hi.x - lo.x, hi.y - lo.y);
    return changeUv(*this, {(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5}, 0.86 / span);
}

bool UvView::pan(Vec2d size, Vec2d delta) {
    if (!validPane(size)) return false;
    const f64 s = std::min(size.x, size.y) * scale;
    return changeUv(*this, {center.x - delta.x / s, center.y - delta.y / s}, scale);
}

bool UvView::wheel(Vec2d size, Vec2d pixel, f64 pixels) {
    if (!validPane(size)) return false;
    const f64 side = std::min(size.x, size.y);
    const f64 next = scale * std::exp(-pixels * 0.0014);
    const f64 requested = side * next;
    if (!(requested > 0 && requested <= std::numeric_limits<f32>::max())) return false;
    const Vec2d shift = anchoredShift({pixel.x - size.x * 0.5, pixel.y - size.y * 0.5}, side * scale, requested);
    return changeUv(*this, {center.x - shift.x, center.y - shift.y}, next);
}

bool solveCursorZoom(bool ortho, Vec2d pixel, Vec2d size, f64 zoom, f64 start,
                     ZoomMotion motion, f64 focal, f64 depth, CursorZoom& result) {
    if (!validPane(size) || !(zoom > 0 && start > 0) || !std::isfinite(zoom) || !std::isfinite(start)) return false;
    f64 requested;
    switch (motion.source) {
        case ZoomSource::WheelPixels:
            requested = zoom * std::exp(-motion.x * (ortho ? 0.004 : 0.0015));
            break;
        case ZoomSource::Drag:
            requested = start * std::exp((motion.x - motion.y) * (ortho ? 3.0 / size.y : 0.007 / std::sqrt(2.0)));
            break;
        case ZoomSource::Pinch:
            if (!(motion.x > 0 && motion.y > 0)) return false;
            requested = start * motion.x / motion.y;
            break;
        case ZoomSource::WheelNotches:
            requested = zoom / std::pow(0.87, motion.x);
            break;
        default: return false;
    }
    if (!(requested > 0) || !std::isfinite(requested)) return false;
    const f64 x = (pixel.x / size.x * 2 - 1) * (size.x / size.y);
    const f64 y = 1 - pixel.y / size.y * 2;
    CursorZoom step{};
    step.scale = requested;
    if (ortho) {
        if (!projectionScaleFits(requested) || !projectionScaleFits(requested / (size.x / size.y))) return false;
        step.pan = anchoredShift({x, y}, zoom, requested);
    } else {
        if (!(focal > 0 && depth > 0) || !std::isfinite(focal)) return false;
        const f64 next = depth / (requested / zoom);
        if (!projectionScaleFits(next)) return false;
        // Use the ray through the cursor even if the picked spline sits several pixels away.
        const f64 dx = x / focal, dy = y / focal;
        step.pan = {dx * (next - depth), dy * (next - depth)};
        step.cursor = {dx * next, dy * next};
        step.depth = next;
    }
    if (!std::isfinite(step.pan.x) || !std::isfinite(step.pan.y) ||
        !std::isfinite(step.cursor.x) || !std::isfinite(step.cursor.y)) return false;
    result = step;
    return true;
}

bool navigationPlaneMm(Vec3d origin, Vec3d direction, Vec3d normal, const Vec3d* remembered,
                       f64 unitsPerMm, Vec3d& point) {
    const auto valid = [](Vec3d p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
    if (!(unitsPerMm > 0) || !std::isfinite(unitsPerMm) || !valid(origin) || !valid(direction) ||
        (remembered && (!valid(normal) || !valid(*remembered)))) return false;
    if (remembered) {
        const Vec3d dir = direction * (1.0 / unitsPerMm);
        const f64 den = dot(dir, normal);
        if (std::abs(den) >= 1e-16) {
            const f64 t = dot(*remembered - origin, normal) / den;
            const Vec3d hit = origin + dir * t;
            if (t > 1e-4 && valid(hit)) {
                point = hit;
                return true;
            }
        }
    }
    if (std::abs(direction.y) < 1e-12) return false;
    const f64 t = -origin.y / direction.y;
    if (!(t > 0)) return false;
    const f64 x = origin.x + direction.x * t, z = origin.z + direction.z * t;
    if (!(std::abs(x) <= 1000 && std::abs(z) <= 1000)) return false;
    point = {x, 0.0, z};
    return true;
}

Vec2d viewPixel(f64 x, f64 y, f64 halfHeight, f64 width, f64 height) noexcept {
    const f64 ndcX = x / (halfHeight * (width / height));
    const f64 ndcY = y / halfHeight;
    return {(ndcX * 0.5 + 0.5) * width, (0.5 - ndcY * 0.5) * height};
}

ViewRay screenRay(Vec2d pixel, Vec2d size, bool ortho, f64 halfHeight,
                  Vec3d eye, Vec3d right, Vec3d up, Vec3d forward) noexcept {
    const f64 ndcX = (pixel.x / size.x) * 2.0 - 1.0;
    const f64 ndcY = 1.0 - (pixel.y / size.y) * 2.0;
    const Vec3d dx = right * (ndcX * (size.x / size.y) * halfHeight);
    const Vec3d dy = up * (ndcY * halfHeight);
    if (ortho) return {eye + dx + dy, forward};
    return {eye, forward + dx + dy};
}

ProjectedPoint projectPointMm(const f64* world12,
                              Vec3d pointMm,
                              bool isOrtho,
                              Vec3d eyeOrOriginMm,
                              Vec3d right,
                              Vec3d up,
                              Vec3d forward,
                              f64 tanHalfFovYOrHalfHMm,
                              f64 viewLeft,
                              f64 viewTop,
                              f64 viewW,
                              f64 viewH,
                              bool clipOrthoDepth,
                              f64 orthoFarMm) {
    ProjectedPoint out{};
    const auto finite3 = [](Vec3d v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite3(pointMm)) return out;
    if (world12) {
        for (int i = 0; i < 12; ++i) {
            if (!std::isfinite(world12[i])) return out;
        }
        out.worldMm = {
            world12[0] * pointMm.x + world12[3] * pointMm.y + world12[6] * pointMm.z + world12[9],
            world12[1] * pointMm.x + world12[4] * pointMm.y + world12[7] * pointMm.z + world12[10],
            world12[2] * pointMm.x + world12[5] * pointMm.y + world12[8] * pointMm.z + world12[11],
        };
    } else {
        out.worldMm = pointMm;
    }
    if (!finite3(out.worldMm) || !finite3(eyeOrOriginMm) ||
        !finite3(right) || !finite3(up) || !finite3(forward) ||
        !std::isfinite(tanHalfFovYOrHalfHMm) || !(tanHalfFovYOrHalfHMm > 0.0) ||
        !std::isfinite(viewLeft) || !std::isfinite(viewTop) ||
        !std::isfinite(viewW) || !std::isfinite(viewH) || !(viewW > 0.0) || !(viewH > 0.0)) {
        return out;
    }

    const Vec3d rel = out.worldMm - eyeOrOriginMm;
    const f64 vx = dot(rel, right);
    const f64 vy = dot(rel, up);
    const f64 vz = dot(rel, forward);
    out.depthMm = vz;
    if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) return out;

    const f64 w = std::max(viewW, 1.0);
    const f64 h = std::max(viewH, 1.0);
    f64 halfHeight = tanHalfFovYOrHalfHMm;
    if (isOrtho) {
        if (clipOrthoDepth && (vz < 0.0 || vz > orthoFarMm)) return out;
    } else {
        const f64 relMag = std::max({std::abs(rel.x), std::abs(rel.y), std::abs(rel.z)});
        if (!(vz > 64.0 * std::numeric_limits<f64>::epsilon() * relMag)) return out;
        halfHeight *= vz;
        if (!(halfHeight > 0.0) || !std::isfinite(halfHeight)) return out;
    }
    const auto px = viewPixel(vx, vy, halfHeight, w, h);
    const f64 sx = viewLeft + px.x, sy = viewTop + px.y;
    if (std::isfinite(sx) && std::isfinite(sy)) {
        out.screen = {sx, sy};
        out.visible = true;
    }
    return out;
}

namespace author_rules {

const char* ReservationLedger::message(Status status) {
    switch (status) {
        case Status::Conflict: return "Author transition would discard reserved IDs";
        case Status::Overflow: return "Author identity count overflow";
        default: return "";
    }
}

ReservationLedger::Status ReservationLedger::admit(size_t before, size_t after) {
    if (before > after || before > ids || (before && !owners)) return Status::Conflict;
    if (after - before > std::numeric_limits<size_t>::max() - ids) return Status::Overflow;
    exchange(before, after);
    return Status::Ok;
}

bool isForbiddenPropertyKey(std::string_view key) {
    return key == "__proto__" || key == "prototype" || key == "constructor";
}

bool isValidHex32(std::string_view id) {
    if (id.size() != 32u) return false;
    for (char c : id) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool isValidAuthorRecordId(std::string_view id, bool strictHex32) {
    if (strictHex32) return isValidHex32(id);
    if (id.empty()) return false;
    if (isForbiddenPropertyKey(id)) return false;
    for (char c : id) {
        if (static_cast<u8>(c) < 0x20u) return false;
    }
    return true;
}

bool isValidOwnerRef(std::string_view owner) {
    return owner == "scene" || isValidHex32(owner);
}

bool isValidFieldName(std::string_view field) {
    if (field.empty() || isForbiddenPropertyKey(field)) return false;
    for (size_t i = 0u; i < field.size();) {
        const u8 first = static_cast<u8>(field[i++]);
        if (first < 0x20u) return false;
        if (first < 0x80u) continue;
        size_t count = 0u;
        u32 cp = 0u;
        u32 minimum = 0u;
        if (first >= 0xC2u && first <= 0xDFu) { count = 1u; cp = first & 0x1Fu; minimum = 0x80u; }
        else if (first >= 0xE0u && first <= 0xEFu) { count = 2u; cp = first & 0x0Fu; minimum = 0x800u; }
        else if (first >= 0xF0u && first <= 0xF4u) { count = 3u; cp = first & 0x07u; minimum = 0x10000u; }
        else return false;
        if (count > field.size() - i) return false;
        for (size_t j = 0u; j < count; ++j) {
            const u8 next = static_cast<u8>(field[i++]);
            if ((next & 0xC0u) != 0x80u) return false;
            cp = (cp << 6u) | (next & 0x3Fu);
        }
        if (cp < minimum || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
    }
    return true;
}

bool isValidObjectName(std::string_view name) {
    if (name.empty()) return false;
    bool nonSpace = false;
    for (char c : name) {
        const u8 b = static_cast<u8>(c);
        if (b == 0u || b < 0x20u || b == 0x7Fu) return false;
        if (c != ' ' && c != '\t') nonSpace = true;
    }
    return nonSpace;
}

CasStatus validateCasRecordStep(bool isNew,
                                bool isRetired,
                                bool sameContent,
                                u64 prevRecordRev,
                                u64 nextRecordRev) {
    if (isRetired) return CasStatus::RetiredIdConflict;
    if (isNew) {
        return (nextRecordRev == 0) ? CasStatus::Ok : CasStatus::NewRecordRevNonZero;
    }
    const u64 expected = prevRecordRev + (sameContent ? 0u : 1u);
    return (nextRecordRev == expected) ? CasStatus::Ok : CasStatus::RecordRevStepInvalid;
}

} // namespace author_rules

} // namespace frame
