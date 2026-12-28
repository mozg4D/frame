#include "core/pure_math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace frame {

namespace {

// JS-compatible Math.round (half toward +infinity, preserving -0.0 in [-0.5, 0)).
f64 jsRound(f64 x) {
    if (!std::isfinite(x)) return x;
    if (x >= -0.5 && x < 0.0) return -0.0;
    const f64 fl = std::floor(x);
    return (x - fl >= 0.5) ? (fl + 1.0) : fl;
}

// Overflow-safe N-argument hypot.
f64 safeHypot(const std::vector<f64>& args) {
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
                                      (c == '.' && i + 1 < raw_.size() &&
                                       std::isdigit(static_cast<unsigned char>(raw_[i + 1])));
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
        else if (name == "round" && check1()) r = jsRound(args[0]);
        else if (name == "trunc" && check1()) r = std::trunc(args[0]);
        else if (name == "sign"  && check1()) r = (args[0] > 0.0) ? 1.0 : (args[0] < 0.0 ? -1.0 : args[0]);
        else if (name == "pow"   && check2()) r = std::pow(args[0], args[1]);
        else if (name == "rad"   && check1()) r = args[0] * (kPiD / 180.0);
        else if (name == "deg"   && check1()) r = args[0] * (180.0 / kPiD);
        else if (name == "clamp" && n == 3u)  r = std::max(args[1], std::min(args[2], args[0]));
        else if (name == "min"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::min(r, args[k]); }
        else if (name == "max"   && n >= 1u) { r = args[0]; for (size_t k = 1; k < n; ++k) r = std::max(r, args[k]); }
        else if (name == "hypot") r = safeHypot(args);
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
        if (takeOp("+")) {
            if (++depth_ > 128) return false;
            const bool ok = parseUnary(out);
            --depth_;
            return ok;
        }
        if (takeOp("-")) {
            if (++depth_ > 128) return false;
            const bool ok = parseUnary(out);
            --depth_;
            if (ok) out = -out;
            return ok;
        }
        return parsePower(out);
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

bool parseFiniteExpression(std::string_view input, f64& outValue) {
    if (input.empty() || input.size() > 4096u * 3u) return false;

    std::string norm;
    norm.reserve(input.size() + 8);
    size_t rawCodepoints = 0u;
    for (size_t i = 0; i < input.size(); ++i) {
        if (++rawCodepoints > 4096u) return false;
        const u8 b0 = static_cast<u8>(input[i]);
        if (b0 == 0u) return false; // Reject embedded NUL bytes
        if (b0 < 128u) {
            norm.push_back(static_cast<char>(b0));
            continue;
        }
        // 2-byte UTF-8 sequences
        if ((b0 & 0xE0u) == 0xC0u && i + 1 < input.size()) {
            const u8 b1 = static_cast<u8>(input[i + 1]);
            if (b0 == 0xD9u && b1 >= 0xA0u && b1 <= 0xA9u) { // Arabic-Indic U+0660..U+0669
                norm.push_back(static_cast<char>('0' + (b1 - 0xA0u)));
                i += 1;
                continue;
            }
            if (b0 == 0xDBu && b1 >= 0xB0u && b1 <= 0xB9u) { // Eastern Arabic / Persian U+06F0..U+06F9
                norm.push_back(static_cast<char>('0' + (b1 - 0xB0u)));
                i += 1;
                continue;
            }
            if (b0 == 0xCFu && b1 == 0x80u) { norm.append("pi"); i += 1; continue; } // π U+03C0
            if (b0 == 0xC3u && b1 == 0x97u) { norm.push_back('*'); i += 1; continue; } // × U+00D7
            if (b0 == 0xC3u && b1 == 0xB7u) { norm.push_back('/'); i += 1; continue; } // ÷ U+00F7
            if (b0 == 0xC2u && b1 == 0xA0u) { norm.push_back(' '); i += 1; continue; } // NBSP U+00A0
            return false;
        }
        // 3-byte UTF-8 sequences
        if ((b0 & 0xF0u) == 0xE0u && i + 2 < input.size()) {
            const u8 b1 = static_cast<u8>(input[i + 1]);
            const u8 b2 = static_cast<u8>(input[i + 2]);
            if (b0 == 0xE2u && b1 == 0x88u && b2 == 0x92u) { norm.push_back('-'); i += 2; continue; } // − U+2212
            if (b0 == 0xE2u && b1 == 0x80u && (b2 == 0x93u || b2 == 0x94u)) { norm.push_back('-'); i += 2; continue; } // –/—
            if (b0 == 0xEFu && b1 == 0xBCu) {
                if (b2 >= 0x90u && b2 <= 0x99u) { // Fullwidth digits U+FF10..U+FF19
                    norm.push_back(static_cast<char>('0' + (b2 - 0x90u)));
                    i += 2;
                    continue;
                }
                if (b2 >= 0xA1u && b2 <= 0xBAu) { // Fullwidth A-Z U+FF21..U+FF3A
                    norm.push_back(static_cast<char>('A' + (b2 - 0xA1u)));
                    i += 2;
                    continue;
                }
                if (b2 == 0x8Cu) { norm.push_back(','); i += 2; continue; } // ，
                if (b2 == 0x8Eu) { norm.push_back('.'); i += 2; continue; } // ．
                if (b2 == 0x8Bu) { norm.push_back('+'); i += 2; continue; } // ＋
                if (b2 == 0x8Du) { norm.push_back('-'); i += 2; continue; } // －
                if (b2 == 0x8Au) { norm.push_back('*'); i += 2; continue; } // ＊
                if (b2 == 0x8Fu) { norm.push_back('/'); i += 2; continue; } // ／
                if (b2 == 0x88u) { norm.push_back('('); i += 2; continue; } // （
                if (b2 == 0x89u) { norm.push_back(')'); i += 2; continue; } // ）
                if (b2 == 0x9Du) { norm.push_back('='); i += 2; continue; } // ＝
                if (b2 == 0x85u) { norm.push_back('%'); i += 2; continue; } // ％
                if (b2 == 0xBEu) { norm.push_back('^'); i += 2; continue; } // ＾
                if (b2 == 0xBFu) { norm.push_back('_'); i += 2; continue; } // ＿
            }
            if (b0 == 0xEFu && b1 == 0xBDu && b2 >= 0x81u && b2 <= 0x9Au) { // Fullwidth a-z U+FF41..U+FF5A
                norm.push_back(static_cast<char>('a' + (b2 - 0x81u)));
                i += 2;
                continue;
            }
            if (b0 == 0xE3u && b1 == 0x80u && b2 == 0x80u) { // Ideographic space U+3000
                norm.push_back(' ');
                i += 2;
                continue;
            }
            return false;
        }
        return false;
    }

    if (norm.size() > 4096) return false;
    ExprParser parser(std::move(norm));
    return parser.parse(outValue);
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

bool solveCursorZoom(bool ortho, Vec2d pixel, Vec2d size, f64 zoom, f64 requested,
                     f64 focal, f64 depth, CursorZoom& result) {
    if (!(size.x > 0 && size.y > 0 && zoom > 0 && requested > 0) ||
        !std::isfinite(size.x) || !std::isfinite(size.y) ||
        !std::isfinite(zoom) || !std::isfinite(requested)) return false;
    const f64 x = (pixel.x / size.x * 2 - 1) * (size.x / size.y);
    const f64 y = 1 - pixel.y / size.y * 2;
    CursorZoom step{};
    if (ortho) {
        const f64 delta = zoom / requested - 1;
        step.pan = {x / zoom * delta, y / zoom * delta};
    } else {
        if (!(focal > 0 && depth > 0) || !std::isfinite(focal)) return false;
        const f64 next = depth / (requested / zoom);
        if (!(next > 0) || !std::isfinite(next)) return false;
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
    const f64 aspect = w / h;
    f64 ndcX = 0.0;
    f64 ndcY = 0.0;
    if (isOrtho) {
        if (clipOrthoDepth && (vz < 0.0 || vz > orthoFarMm)) return out;
        const f64 halfH = std::max(tanHalfFovYOrHalfHMm, 1e-9);
        const f64 halfW = halfH * aspect;
        ndcX = vx / halfW;
        ndcY = vy / halfH;
    } else {
        const f64 relMag = std::max({std::abs(rel.x), std::abs(rel.y), std::abs(rel.z), 1.0});
        const f64 eyeEps = std::max(1e-9, 64.0 * std::numeric_limits<f64>::epsilon() * relMag);
        if (!(vz > eyeEps)) return out;
        const f64 denom = vz * tanHalfFovYOrHalfHMm;
        if (!(denom > 0.0) || !std::isfinite(denom)) return out;
        ndcX = vx / (denom * aspect);
        ndcY = vy / denom;
    }
    const f64 sx = viewLeft + (ndcX * 0.5 + 0.5) * w;
    const f64 sy = viewTop + (0.5 - ndcY * 0.5) * h;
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
        case Status::OwnerLimit: return "Author identity reservation owner limit";
        case Status::DocumentLimit: return "Author identity reservation document limit";
        default: return "";
    }
}

ReservationLedger::Status ReservationLedger::admit(size_t before, size_t after) {
    if (before > after || before > ids || (before && !owners)) return Status::Conflict;
    if (after > perOwner) return Status::OwnerLimit;
    if (owners > maxOwners || (owners == maxOwners && !before && after) ||
        ids > maxIds || after - before > maxIds - ids) return Status::DocumentLimit;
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
    if (id.empty() || id.size() > kMaxRecordIdLength) return false;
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
    size_t units = 0u;
    for (size_t i = 0u; i < field.size();) {
        const u8 first = static_cast<u8>(field[i++]);
        if (first < 0x20u) return false;
        if (first < 0x80u) {
            ++units;
            if (units > kMaxFieldNameLength) return false;
            continue;
        }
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
        units += (cp >= 0x10000u) ? 2u : 1u;
        if (units > kMaxFieldNameLength) return false;
    }
    return units >= 1u;
}

bool isValidObjectName(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameLength) return false;
    bool nonSpace = false;
    for (char c : name) {
        const u8 b = static_cast<u8>(c);
        if (b == 0u || b < 0x20u || b == 0x7Fu) return false;
        if (c != ' ' && c != '\t') nonSpace = true;
    }
    return nonSpace;
}

CasStatus validateCasEnvelope(u64 currentEpoch,
                              u64 expectedEpoch,
                              u64 currentEnvRev,
                              u64 expectedEnvRev,
                              size_t activeCountAfter,
                              size_t retiredCountAfter) {
    if (expectedEpoch != 0 && expectedEpoch != currentEpoch) return CasStatus::EpochConflict;
    if (expectedEnvRev != currentEnvRev) return CasStatus::EnvelopeRevConflict;
    if (activeCountAfter > kMaxRecordsPerOwner) return CasStatus::RecordLimitExceeded;
    if (retiredCountAfter > kMaxRetiredPerOwner) return CasStatus::RetiredLimitExceeded;
    return CasStatus::Ok;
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
