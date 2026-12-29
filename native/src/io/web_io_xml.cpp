#include "io/web_io.hpp"

#include "geometry/spline_authoring.hpp"
#include "io/gzip_codec.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::io {

namespace {

constexpr f64 kF32MaxD = 3.402823466e38;

inline u16 readU16LE(const u8* p) {
    u16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}
inline u32 readU32LE(const u8* p) {
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
inline u64 readU64LE(const u8* p) {
    return static_cast<u64>(readU32LE(p)) | (static_cast<u64>(readU32LE(p + 4)) << 32);
}

inline bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

inline char toLowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) out[i] = toLowerAscii(s[i]);
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}

std::string_view trimAscii(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && isAsciiSpace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && isAsciiSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool isValidUtf8(std::span<const u8> bytes) {
    size_t i = 0;
    const size_t n = bytes.size();
    while (i < n) {
        const u8 b0 = bytes[i];
        if (b0 < 0x80u) {
            ++i;
            continue;
        }
        if (b0 < 0xC2u || b0 > 0xF4u) return false;
        if (b0 < 0xE0u) {
            if (i + 1 >= n) return false;
            if ((bytes[i + 1] & 0xC0u) != 0x80u) return false;
            i += 2;
        } else if (b0 < 0xF0u) {
            if (i + 2 >= n) return false;
            const u8 b1 = bytes[i + 1], b2 = bytes[i + 2];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false; // overlong
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; // UTF-16 surrogates
            i += 3;
        } else {
            if (i + 3 >= n) return false;
            const u8 b1 = bytes[i + 1], b2 = bytes[i + 2], b3 = bytes[i + 3];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false; // overlong
            if (b0 == 0xF4u && b1 > 0x8Fu) return false; // > U+10FFFF
            i += 4;
        }
    }
    return true;
}

void appendUtf8Codepoint(std::string& out, u32 cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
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

bool containsCaseInsensitive(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (toLowerAscii(hay[i + j]) != toLowerAscii(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

// =============================================================================
// Strict Namespace-Aware XML DOM Parser (shared by SVG & 3MF)
// =============================================================================

struct XmlAttr {
    std::string qname;
    std::string localName;
    std::string nsUri;
    std::string value;
};

struct XmlNode {
    i32                                          parent = -1;
    std::string                                  qname;
    std::string                                  localName;
    std::string                                  nsUri;
    std::unordered_map<std::string, std::string> nsBindings;
    std::vector<XmlAttr>                         attrs;
    std::vector<u32>                             children;

    const std::string* findAttr(std::string_view name) const {
        for (const auto& a : attrs) {
            if (a.qname == name) return &a.value;
        }
        return nullptr;
    }

    const std::string* findAttrNS(std::string_view ns, std::string_view local) const {
        for (const auto& a : attrs) {
            if (a.nsUri == ns && a.localName == local) return &a.value;
        }
        return nullptr;
    }

    bool hasAttr(std::string_view name) const {
        return findAttr(name) != nullptr;
    }
};

struct XmlDoc {
    std::vector<XmlNode> nodes;
    i32                  root = -1;

    bool lookupNamespace(i32 nodeIdx, std::string_view prefix, std::string& outUri) const {
        if (prefix == "xml") {
            outUri = "http://www.w3.org/XML/1998/namespace";
            return true;
        }
        if (prefix == "xmlns") {
            outUri = "http://www.w3.org/2000/xmlns/";
            return true;
        }
        std::string key(prefix);
        i32 cur = nodeIdx;
        while (cur >= 0 && static_cast<size_t>(cur) < nodes.size()) {
            const auto& m = nodes[static_cast<size_t>(cur)].nsBindings;
            if (auto it = m.find(key); it != m.end()) {
                outUri = it->second;
                return true;
            }
            const auto& node = nodes[static_cast<size_t>(cur)];
            if (cur != nodeIdx && prefix.empty() && node.qname.find(':') == std::string::npos) {
                outUri = node.nsUri;
                return true;
            }
            cur = node.parent;
        }
        outUri.clear();
        return prefix.empty();
    }
};

bool decodeXmlAttrEntities(std::string_view raw, std::string& out) {
    out.clear();
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '<') return false; // Disallowed literal '<' in XML attribute value
        if (raw[i] != '&') {
            out.push_back(raw[i++]);
            continue;
        }
        const size_t semi = raw.find(';', i + 1);
        if (semi == std::string_view::npos) return false;
        const std::string_view ent = raw.substr(i + 1, semi - i - 1);
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (ent.size() >= 2 && ent[0] == '#') {
            u32 cp = 0;
            bool ok = false;
            if (ent[1] == 'x' || ent[1] == 'X') {
                if (ent.size() > 2) {
                    const auto r = std::from_chars(ent.data() + 2, ent.data() + ent.size(), cp, 16);
                    ok = (r.ec == std::errc{} && r.ptr == ent.data() + ent.size());
                }
            } else {
                const auto r = std::from_chars(ent.data() + 1, ent.data() + ent.size(), cp, 10);
                ok = (r.ec == std::errc{} && r.ptr == ent.data() + ent.size());
            }
            if (!ok || cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
            appendUtf8Codepoint(out, cp);
        } else {
            return false;
        }
        i = semi + 1;
    }
    return true;
}

bool isXmlNameStart(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c >= 0x80u;
}
bool isXmlNameChar(unsigned char c) {
    return isXmlNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

bool parseXmlDom(std::span<const u8> bytes, XmlDoc& doc, std::string* outError) {
    doc = XmlDoc{};
    auto fail = [&](const char* msg) {
        if (outError) *outError = msg;
        return false;
    };
    if (!isValidUtf8(bytes)) return fail("Invalid UTF-8 in package XML");
    std::string_view xml(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (xml.starts_with("\xEF\xBB\xBF")) xml.remove_prefix(3);
    if (containsCaseInsensitive(xml, "<!DOCTYPE") || containsCaseInsensitive(xml, "<!ENTITY")) {
        return fail("Unsupported XML declaration");
    }

    std::vector<u32> stack;
    size_t pos = 0;
    const size_t n = xml.size();
    bool rootClosed = false;

    while (pos < n) {
        const size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) {
            if (stack.empty()) {
                for (size_t k = pos; k < n; ++k) {
                    if (!isAsciiSpace(xml[k])) return fail("Invalid package XML");
                }
            } else {
                return fail("Invalid package XML");
            }
            break;
        }
        if (stack.empty()) {
            for (size_t k = pos; k < lt; ++k) {
                if (!isAsciiSpace(xml[k])) return fail("Invalid package XML");
            }
        }
        pos = lt;
        if (xml.substr(pos).starts_with("<!--")) {
            const size_t end = xml.find("-->", pos + 4);
            if (end == std::string_view::npos) return fail("Invalid package XML");
            pos = end + 3;
            continue;
        }
        if (xml.substr(pos).starts_with("<![CDATA[")) {
            if (stack.empty()) return fail("Invalid package XML");
            const size_t end = xml.find("]]>", pos + 9);
            if (end == std::string_view::npos) return fail("Invalid package XML");
            pos = end + 3;
            continue;
        }
        if (xml.substr(pos).starts_with("<?")) {
            const size_t end = xml.find("?>", pos + 2);
            if (end == std::string_view::npos) return fail("Invalid package XML");
            pos = end + 2;
            continue;
        }
        if (pos + 1 < n && xml[pos + 1] == '!') {
            return fail("Unsupported XML declaration");
        }
        if (pos + 1 < n && xml[pos + 1] == '/') {
            // Closing tag
            pos += 2;
            const size_t nameStart = pos;
            while (pos < n && isXmlNameChar(static_cast<unsigned char>(xml[pos]))) ++pos;
            const std::string_view closeName = xml.substr(nameStart, pos - nameStart);
            while (pos < n && isAsciiSpace(xml[pos])) ++pos;
            if (pos >= n || xml[pos] != '>' || closeName.empty() || stack.empty()) {
                return fail("Invalid package XML");
            }
            ++pos;
            const u32 openIdx = stack.back();
            if (doc.nodes[openIdx].qname != closeName) return fail("Invalid package XML");
            stack.pop_back();
            if (stack.empty()) rootClosed = true;
            continue;
        }

        // Opening tag
        if (rootClosed) return fail("Invalid package XML");
        ++pos; // skip '<'
        if (pos >= n || !isXmlNameStart(static_cast<unsigned char>(xml[pos]))) {
            return fail("Invalid package XML");
        }
        const size_t nameStart = pos;
        while (pos < n && isXmlNameChar(static_cast<unsigned char>(xml[pos]))) ++pos;
        const std::string_view tagQName = xml.substr(nameStart, pos - nameStart);
        if (doc.nodes.size() >= INT32_MAX) return fail("XML node index overflow");

        XmlNode node{};
        node.parent = stack.empty() ? -1 : static_cast<i32>(stack.back());
        node.qname.assign(tagQName);

        struct RawAttr {
            std::string qname;
            std::string value;
        };
        std::vector<RawAttr> rawAttrs;
        bool selfClose = false;

        while (true) {
            const size_t wsStart = pos;
            while (pos < n && isAsciiSpace(xml[pos])) ++pos;
            if (pos >= n) return fail("Invalid package XML");
            if (xml[pos] == '>') {
                ++pos;
                break;
            }
            if (xml[pos] == '/' && pos + 1 < n && xml[pos + 1] == '>') {
                selfClose = true;
                pos += 2;
                break;
            }
            if (pos == wsStart) return fail("Invalid package XML"); // Missing space before attr
            if (!isXmlNameStart(static_cast<unsigned char>(xml[pos]))) return fail("Invalid package XML");
            const size_t aStart = pos;
            while (pos < n && isXmlNameChar(static_cast<unsigned char>(xml[pos]))) ++pos;
            const std::string_view aName = xml.substr(aStart, pos - aStart);
            while (pos < n && isAsciiSpace(xml[pos])) ++pos;
            if (pos >= n || xml[pos] != '=') return fail("Invalid package XML");
            ++pos;
            while (pos < n && isAsciiSpace(xml[pos])) ++pos;
            if (pos >= n || (xml[pos] != '"' && xml[pos] != '\'')) return fail("Invalid package XML");
            const char quote = xml[pos++];
            const size_t vStart = pos;
            const size_t vEnd = xml.find(quote, pos);
            if (vEnd == std::string_view::npos) return fail("Invalid package XML");
            std::string decoded;
            if (!decodeXmlAttrEntities(xml.substr(vStart, vEnd - vStart), decoded)) {
                return fail("Invalid package XML");
            }
            pos = vEnd + 1;

            if (aName == "xmlns") {
                if (node.nsBindings.contains("")) return fail("Invalid package XML");
                node.nsBindings[""] = decoded;
            } else if (aName.starts_with("xmlns:")) {
                const std::string pref(aName.substr(6));
                if (pref.empty() || node.nsBindings.contains(pref)) return fail("Invalid package XML");
                node.nsBindings[pref] = decoded;
            } else {
                rawAttrs.push_back({std::string(aName), std::move(decoded)});
            }
        }

        const u32 nodeIdx = static_cast<u32>(doc.nodes.size());
        doc.nodes.push_back(std::move(node));
        if (doc.root < 0) doc.root = static_cast<i32>(nodeIdx);
        else doc.nodes[stack.back()].children.push_back(nodeIdx);

        // Resolve element namespace
        {
            const std::string qn = doc.nodes[nodeIdx].qname;
            const size_t colon = qn.find(':');
            if (colon == std::string::npos) {
                doc.nodes[nodeIdx].localName = qn;
                std::string uri;
                doc.lookupNamespace(static_cast<i32>(nodeIdx), "", uri);
                doc.nodes[nodeIdx].nsUri = std::move(uri);
            } else {
                if (colon == 0 || colon + 1 >= qn.size() || qn.find(':', colon + 1) != std::string::npos) {
                    return fail("Invalid package XML");
                }
                const std::string_view pref(qn.data(), colon);
                doc.nodes[nodeIdx].localName = qn.substr(colon + 1);
                std::string uri;
                if (!doc.lookupNamespace(static_cast<i32>(nodeIdx), pref, uri)) {
                    return fail("Invalid package XML");
                }
                doc.nodes[nodeIdx].nsUri = std::move(uri);
            }
        }

        // Resolve attribute namespaces & check duplicates
        auto& outAttrs = doc.nodes[nodeIdx].attrs;
        outAttrs.reserve(rawAttrs.size());
        for (auto& ra : rawAttrs) {
            XmlAttr attr{};
            attr.qname = ra.qname;
            attr.value = std::move(ra.value);
            const size_t colon = attr.qname.find(':');
            if (colon == std::string::npos) {
                attr.localName = attr.qname;
            } else {
                if (colon == 0 || colon + 1 >= attr.qname.size() || attr.qname.find(':', colon + 1) != std::string::npos) {
                    return fail("Invalid package XML");
                }
                const std::string_view pref(attr.qname.data(), colon);
                attr.localName = attr.qname.substr(colon + 1);
                if (!doc.lookupNamespace(static_cast<i32>(nodeIdx), pref, attr.nsUri)) {
                    return fail("Invalid package XML");
                }
            }
            for (const auto& prev : outAttrs) {
                if (prev.nsUri == attr.nsUri && prev.localName == attr.localName) {
                    return fail("Invalid package XML");
                }
            }
            outAttrs.push_back(std::move(attr));
        }

        if (!selfClose) {
            stack.push_back(nodeIdx);
        } else if (stack.empty()) {
            rootClosed = true;
        }
    }

    if (doc.root < 0 || !rootClosed || !stack.empty()) return fail("Invalid package XML");
    return true;
}

} // namespace

// =============================================================================
// 1. Unified SVG Decoder (exact parity with index.html decodeSVG)
// =============================================================================

namespace {

constexpr std::string_view kSvgNs      = "http://www.w3.org/2000/svg";
constexpr std::string_view kXlinkNs    = "http://www.w3.org/1999/xlink";
constexpr std::string_view kInkscapeNs = "http://www.inkscape.org/namespaces/inkscape";

// Strips a single safe `<!DOCTYPE svg (PUBLIC "..." "..." | SYSTEM "...")>` declaration (case-insensitive).
std::string stripSafeSvgDoctype(std::string_view text) {
    size_t pos = 0;
    while (pos + 10 < text.size()) {
        const size_t lt = text.find('<', pos);
        if (lt == std::string_view::npos) break;
        if (lt + 10 <= text.size() && equalsIgnoreCase(text.substr(lt, 9), "<!DOCTYPE")) {
            size_t p = lt + 9;
            const size_t ws1 = p;
            while (p < text.size() && isAsciiSpace(text[p])) ++p;
            if (p > ws1 && p + 3 <= text.size() && equalsIgnoreCase(text.substr(p, 3), "svg")) {
                p += 3;
                const size_t ws2 = p;
                while (p < text.size() && isAsciiSpace(text[p])) ++p;
                auto skipQuoted = [&]() -> bool {
                    if (p >= text.size() || text[p] != '"') return false;
                    const size_t end = text.find('"', p + 1);
                    if (end == std::string_view::npos) return false;
                    p = end + 1;
                    return true;
                };
                bool matched = false;
                if (p > ws2 && p + 6 <= text.size() && equalsIgnoreCase(text.substr(p, 6), "PUBLIC")) {
                    p += 6;
                    const size_t w = p;
                    while (p < text.size() && isAsciiSpace(text[p])) ++p;
                    if (p > w && skipQuoted()) {
                        const size_t w2 = p;
                        while (p < text.size() && isAsciiSpace(text[p])) ++p;
                        if (p > w2 && skipQuoted()) matched = true;
                    }
                } else if (p > ws2 && p + 6 <= text.size() && equalsIgnoreCase(text.substr(p, 6), "SYSTEM")) {
                    p += 6;
                    const size_t w = p;
                    while (p < text.size() && isAsciiSpace(text[p])) ++p;
                    if (p > w && skipQuoted()) matched = true;
                }
                if (matched) {
                    while (p < text.size() && isAsciiSpace(text[p])) ++p;
                    if (p < text.size() && text[p] == '>') {
                        std::string out;
                        out.reserve(text.size() - (p + 1 - lt));
                        out.append(text.substr(0, lt));
                        out.append(text.substr(p + 1));
                        return out;
                    }
                }
            }
        }
        pos = lt + 1;
    }
    return std::string(text);
}

// Strict SVG number grammar: [+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?
bool matchSvgNumber(std::string_view src, size_t at, size_t& outEnd, f64& outVal) {
    const size_t n = src.size();
    size_t i = at;
    if (i < n && (src[i] == '+' || src[i] == '-')) ++i;
    const size_t d1Start = i;
    while (i < n && src[i] >= '0' && src[i] <= '9') ++i;
    const bool hasInt = (i > d1Start);
    bool hasFrac = false;
    if (i < n && src[i] == '.') {
        ++i;
        const size_t d2Start = i;
        while (i < n && src[i] >= '0' && src[i] <= '9') ++i;
        hasFrac = (i > d2Start);
    }
    if (!hasInt && !hasFrac) return false;
    if (i < n && (src[i] == 'e' || src[i] == 'E')) {
        size_t ePos = i + 1;
        if (ePos < n && (src[ePos] == '+' || src[ePos] == '-')) ++ePos;
        const size_t eDigits = ePos;
        while (ePos < n && src[ePos] >= '0' && src[ePos] <= '9') ++ePos;
        if (ePos > eDigits) i = ePos;
    }
    // Parse exact matched substring via null-terminated stack buffer (or string for huge tokens).
    const size_t len = i - at;
    f64 val = 0.0;
    if (len < 128) {
        char buf[128];
        std::memcpy(buf, src.data() + at, len);
        buf[len] = '\0';
        char* endPtr = nullptr;
        val = std::strtod(buf, &endPtr);
        if (endPtr != buf + len || !std::isfinite(val)) return false;
    } else {
        std::string tmp(src.data() + at, len);
        char* endPtr = nullptr;
        val = std::strtod(tmp.c_str(), &endPtr);
        if (endPtr != tmp.c_str() + len || !std::isfinite(val)) return false;
    }
    outEnd = i;
    outVal = val;
    return true;
}

struct SvgScanner {
    std::string_view src;
    size_t           at = 0;

    void skip() {
        while (at < src.size() && (isAsciiSpace(src[at]) || src[at] == ',')) ++at;
    }
    bool hasNext() {
        skip();
        return at < src.size();
    }
    char peek() {
        skip();
        return at < src.size() ? src[at] : '\0';
    }
    char command() {
        skip();
        return at < src.size() ? src[at++] : '\0';
    }
    bool number(f64& out) {
        skip();
        size_t end = at;
        if (!matchSvgNumber(src, at, end, out)) return false;
        at = end;
        return true;
    }
    bool flag(int& out) {
        skip();
        if (at >= src.size() || (src[at] != '0' && src[at] != '1')) return false;
        out = (src[at++] == '1') ? 1 : 0;
        return true;
    }
};

bool parseSvgNumberList(std::string_view src, std::vector<f64>& out) {
    out.clear();
    SvgScanner s{src, 0};
    while (s.hasNext()) {
        f64 v = 0.0;
        if (!s.number(v)) return false;
        out.push_back(v);
    }
    return true;
}

using SvgMat = std::array<f64, 6>; // [a, b, c, d, e, f]

inline SvgMat svgMul(const SvgMat& a, const SvgMat& b) {
    return {
        a[0] * b[0] + a[2] * b[1],
        a[1] * b[0] + a[3] * b[1],
        a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3],
        a[0] * b[4] + a[2] * b[5] + a[4],
        a[1] * b[4] + a[3] * b[5] + a[5],
    };
}

inline Vec3d svgPoint(const SvgMat& m, Vec2d p) {
    return {m[0] * p.x + m[2] * p.y + m[4], -(m[1] * p.x + m[3] * p.y + m[5]), 0.0};
}

bool parseSvgTransformAttr(std::string_view src, SvgMat& out) {
    out = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    size_t i = 0;
    const size_t n = src.size();
    while (i < n) {
        while (i < n && (isAsciiSpace(src[i]) || src[i] == ',')) ++i;
        if (i >= n) break;
        const size_t fnStart = i;
        while (i < n && ((src[i] >= 'a' && src[i] <= 'z') || (src[i] >= 'A' && src[i] <= 'Z'))) ++i;
        const std::string_view fn = src.substr(fnStart, i - fnStart);
        if (fn.empty()) return false;
        while (i < n && isAsciiSpace(src[i])) ++i;
        if (i >= n || src[i] != '(') return false;
        ++i;
        const size_t close = src.find(')', i);
        if (close == std::string_view::npos) return false;
        std::vector<f64> a;
        if (!parseSvgNumberList(src.substr(i, close - i), a)) return false;
        i = close + 1;

        SvgMat q{1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
        if (fn == "matrix" && a.size() == 6) {
            q = {a[0], a[1], a[2], a[3], a[4], a[5]};
        } else if (fn == "translate" && (a.size() == 1 || a.size() == 2)) {
            q = {1.0, 0.0, 0.0, 1.0, a[0], a.size() == 2 ? a[1] : 0.0};
        } else if (fn == "scale" && (a.size() == 1 || a.size() == 2)) {
            q = {a[0], 0.0, 0.0, a.size() == 2 ? a[1] : a[0], 0.0, 0.0};
        } else if (fn == "rotate" && (a.size() == 1 || a.size() == 3)) {
            const f64 rad = a[0] * (kPiD / 180.0);
            const f64 c = std::cos(rad), s = std::sin(rad);
            q = {c, s, -s, c, 0.0, 0.0};
            if (a.size() == 3) {
                q = svgMul(svgMul({1.0, 0.0, 0.0, 1.0, a[1], a[2]}, q),
                           {1.0, 0.0, 0.0, 1.0, -a[1], -a[2]});
            }
        } else if (fn == "skewX" && a.size() == 1) {
            q = {1.0, 0.0, std::tan(a[0] * (kPiD / 180.0)), 1.0, 0.0, 0.0};
        } else if (fn == "skewY" && a.size() == 1) {
            q = {1.0, std::tan(a[0] * (kPiD / 180.0)), 0.0, 1.0, 0.0, 0.0};
        } else {
            return false;
        }
        out = svgMul(out, q);
        for (f64 v : out) {
            if (!std::isfinite(v)) return false;
        }
    }
    return true;
}

bool svgUnitToMm(std::string_view unitLower, f64& outScale) {
    if (unitLower.empty() || unitLower == "px") { outScale = 25.4 / 96.0; return true; }
    if (unitLower == "mm") { outScale = 1.0; return true; }
    if (unitLower == "cm") { outScale = 10.0; return true; }
    if (unitLower == "in") { outScale = 25.4; return true; }
    if (unitLower == "pt") { outScale = 25.4 / 72.0; return true; }
    if (unitLower == "pc") { outScale = 25.4 / 6.0; return true; }
    if (unitLower == "q")  { outScale = 0.25; return true; }
    return false;
}

bool parseSvgPhysicalLength(std::string_view raw, f64& outMm) {
    std::string_view s = trimAscii(raw);
    size_t numEnd = 0;
    f64 val = 0.0;
    if (!matchSvgNumber(s, 0, numEnd, val) || val <= 0.0) return false;
    const std::string unit = toLowerCopy(trimAscii(s.substr(numEnd)));
    f64 uScale = 0.0;
    if (!svgUnitToMm(unit, uScale)) return false;
    outMm = val * uScale;
    return std::isfinite(outMm) && outMm > 0.0;
}

bool parseSvgShapeLength(const XmlNode& node, std::string_view attr,
                         int axis, f64 vpW, f64 vpH, f64 fallback, f64& outUser) {
    const std::string* p = node.findAttr(attr);
    if (!p) {
        outUser = fallback;
        return true;
    }
    std::string_view s = trimAscii(*p);
    size_t numEnd = 0;
    f64 val = 0.0;
    if (!matchSvgNumber(s, 0, numEnd, val)) return false;
    const std::string unit = toLowerCopy(trimAscii(s.substr(numEnd)));
    if (unit.empty()) {
        outUser = val;
        return std::isfinite(outUser);
    }
    if (unit == "%") {
        const f64 ref = (axis == 2) ? (std::hypot(vpW, vpH) / std::sqrt(2.0))
                                    : ((axis == 1) ? vpH : vpW);
        outUser = val * ref * 0.01;
        return std::isfinite(outUser);
    }
    f64 uScale = 0.0;
    if (!svgUnitToMm(unit, uScale)) return false;
    outUser = val * (uScale / (25.4 / 96.0));
    return std::isfinite(outUser);
}

// Checks CSS inline style for `prop : val` (if val non-empty) or `prop :` (any value).
bool styleHasDecl(std::string_view style, std::string_view propLower, std::string_view valueLower) {
    size_t pos = 0;
    while (pos < style.size()) {
        size_t semi = style.find(';', pos);
        if (semi == std::string_view::npos) semi = style.size();
        const std::string_view decl = trimAscii(style.substr(pos, semi - pos));
        pos = semi + 1;
        const size_t colon = decl.find(':');
        if (colon == std::string_view::npos) continue;
        const std::string_view name = trimAscii(decl.substr(0, colon));
        if (!equalsIgnoreCase(name, propLower)) continue;
        if (valueLower.empty()) return true;
        const std::string_view val = trimAscii(decl.substr(colon + 1));
        // Matches JS `display\s*:\s*none` prefix inside declaration
        if (val.size() >= valueLower.size() && equalsIgnoreCase(val.substr(0, valueLower.size()), valueLower)) {
            return true;
        }
    }
    return false;
}

bool finiteF32Vec3(Vec3d v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           std::abs(v.x) <= kF32MaxD && std::abs(v.y) <= kF32MaxD && std::abs(v.z) <= kF32MaxD;
}

struct SvgPathBuilder {
    SplineCageData cage{};
    SvgMat         mat{};
    i32            curSeqIdx     = -1;
    Vec2d          current{0.0, 0.0};
    Vec2d          start{0.0, 0.0};
    u32            firstVert = kInvalidU32;
    u32            lastVert  = kInvalidU32;
    bool           ok        = true;

    explicit SvgPathBuilder(const SvgMat& m) : mat(m) {
        cage.version     = 2;
        cage.approxAngle = 10.0;
        cage.nextId      = 1;
    }

    static bool same2(Vec2d a, Vec2d b) { return a.x == b.x && a.y == b.y; }
    static Vec2d lerp2(Vec2d a, Vec2d b, f64 t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }

    void dropEmptySeq() {
        if (curSeqIdx >= 0 && cage.sequences[static_cast<size_t>(curSeqIdx)].segments.empty()) {
            cage.sequences.erase(cage.sequences.begin() + curSeqIdx);
            if (firstVert != kInvalidU32 && firstVert + 1 == cage.vertices.size()) {
                cage.vertices.pop_back();
            }
            curSeqIdx = -1;
            firstVert = lastVert = kInvalidU32;
        }
    }

    bool move(Vec2d p) {
        if (!ok) return false;
        dropEmptySeq();
        const Vec3d world = svgPoint(mat, p);
        if (!finiteF32Vec3(world)) { ok = false; return false; }
        SplineSequence seq{};
        seq.id     = spline_authoring::nextBase36Id(cage.nextId, 'q');
        seq.closed = false;
        seq.first  = kInvalidU32;
        curSeqIdx  = static_cast<i32>(cage.sequences.size());
        cage.sequences.push_back(std::move(seq));
        current = start = p;
        const u32 vi = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({spline_authoring::nextBase36Id(cage.nextId, 'v'), world});
        firstVert = lastVert = vi;
        return true;
    }

    bool emit(Vec2d end, Vec2d c1, Vec2d c2, int depth = 0) {
        if (!ok) return false;
        if (curSeqIdx < 0 || cage.sequences[static_cast<size_t>(curSeqIdx)].closed) {
            if (!move(current)) return false;
        }
        if (same2(current, end)) {
            if (same2(c1, current) && same2(c2, current)) return true;
            if (depth >= 4) { ok = false; return false; }
            const Vec2d a = lerp2(current, c1, 0.5);
            const Vec2d b = lerp2(c1, c2, 0.5);
            const Vec2d c = lerp2(c2, end, 0.5);
            const Vec2d ab = lerp2(a, b, 0.5);
            const Vec2d bc = lerp2(b, c, 0.5);
            const Vec2d mid = lerp2(ab, bc, 0.5);
            return emit(mid, a, ab, depth + 1) && emit(end, bc, c, depth + 1);
        }
        if (cage.segments.size() >= kInvalidU32) { ok = false; return false; }
        const Vec3d a  = cage.vertices[lastVert].pos;
        const Vec3d p  = svgPoint(mat, end);
        const Vec3d ca = svgPoint(mat, c1);
        const Vec3d cb = svgPoint(mat, c2);
        if (!finiteF32Vec3(p) || !finiteF32Vec3(ca) || !finiteF32Vec3(cb)) { ok = false; return false; }
        u32 bVert = kInvalidU32;
        if (same2(end, start)) {
            bVert = firstVert;
        } else {
            bVert = static_cast<u32>(cage.vertices.size());
            cage.vertices.push_back({spline_authoring::nextBase36Id(cage.nextId, 'v'), p});
        }
        if (lastVert == bVert) { ok = false; return false; }
        auto& seq = cage.sequences[static_cast<size_t>(curSeqIdx)];
        SplineSegment seg{};
        seg.id       = spline_authoring::nextBase36Id(cage.nextId, 's');
        seg.a        = lastVert;
        seg.b        = bVert;
        seg.ha       = ca - a;
        seg.hb       = cb - p;
        seg.sequence = seq.id;
        const u32 segIdx = static_cast<u32>(cage.segments.size());
        cage.segments.push_back(std::move(seg));
        seq.segments.push_back(segIdx);
        if (seq.first == kInvalidU32) seq.first = lastVert;
        lastVert = bVert;
        current  = end;
        return true;
    }

    bool emitLine(Vec2d end) {
        return emit(end, lerp2(current, end, 1.0 / 3.0), lerp2(current, end, 2.0 / 3.0));
    }

    bool emitArc(f64 rx, f64 ry, f64 angleDeg, int large, int sweep, Vec2d end) {
        rx = std::abs(rx);
        ry = std::abs(ry);
        if (same2(current, end)) return true;
        if (rx == 0.0 || ry == 0.0) return emitLine(end);
        const f64 phi = angleDeg * (kPiD / 180.0);
        const f64 c = std::cos(phi), s = std::sin(phi);
        const f64 dx = (current.x - end.x) * 0.5;
        const f64 dy = (current.y - end.y) * 0.5;
        const f64 x  = c * dx + s * dy;
        const f64 y  = -s * dx + c * dy;
        const f64 sc = (x * x) / (rx * rx) + (y * y) / (ry * ry);
        if (sc > 1.0) {
            const f64 rt = std::sqrt(sc);
            rx *= rt;
            ry *= rt;
        }
        const f64 rx2 = rx * rx, ry2 = ry * ry, x2 = x * x, y2 = y * y;
        const f64 den = rx2 * y2 + ry2 * x2;
        if (den <= 0.0) { ok = false; return false; }
        const f64 factor = ((large == sweep) ? -1.0 : 1.0) *
                           std::sqrt(std::max(0.0, (rx2 * ry2 - rx2 * y2 - ry2 * x2) / den));
        const f64 cx = factor * rx * y / ry;
        const f64 cy = -factor * ry * x / rx;
        const Vec2d center{c * cx - s * cy + (current.x + end.x) * 0.5,
                           s * cx + c * cy + (current.y + end.y) * 0.5};
        const Vec2d u{(x - cx) / rx, (y - cy) / ry};
        const Vec2d v{(-x - cx) / rx, (-y - cy) / ry};
        const f64 theta = std::atan2(u.y, u.x);
        f64 delta = std::atan2(u.x * v.y - u.y * v.x, u.x * v.x + u.y * v.y);
        if (!sweep && delta > 0.0) delta -= 2.0 * kPiD;
        if (sweep  && delta < 0.0) delta += 2.0 * kPiD;
        const int count = static_cast<int>(std::ceil(std::abs(delta) / (kPiD * 0.5)));
        if (count <= 0 || count > 4 || !std::isfinite(center.x) || !std::isfinite(center.y) ||
            !std::isfinite(theta) || !std::isfinite(delta)) {
            ok = false;
            return false;
        }
        const f64 step = delta / static_cast<f64>(count);
        auto position = [&](f64 t) -> Vec2d {
            return {center.x + c * rx * std::cos(t) - s * ry * std::sin(t),
                    center.y + s * rx * std::cos(t) + c * ry * std::sin(t)};
        };
        auto tangent = [&](f64 t) -> Vec2d {
            return {-c * rx * std::sin(t) - s * ry * std::cos(t),
                    -s * rx * std::sin(t) + c * ry * std::cos(t)};
        };
        for (int i = 0; i < count; ++i) {
            const f64 a = theta + static_cast<f64>(i) * step;
            const f64 b = a + step;
            const f64 k = (4.0 / 3.0) * std::tan(step * 0.25);
            const Vec2d p = position(a);
            const Vec2d pb = position(b);
            const Vec2d target = (i == count - 1) ? end : pb;
            const Vec2d ta = tangent(a);
            const Vec2d tb = tangent(b);
            if (!emit(target, {p.x + k * ta.x, p.y + k * ta.y}, {pb.x - k * tb.x, pb.y - k * tb.y})) {
                return false;
            }
        }
        return true;
    }

    bool closePath() {
        if (!ok || curSeqIdx < 0) return false;
        if (!same2(current, start)) {
            if (!emitLine(start)) return false;
        }
        cage.sequences[static_cast<size_t>(curSeqIdx)].closed = true;
        current  = start;
        lastVert = firstVert;
        return true;
    }

    bool parseD(std::string_view d) {
        SvgScanner s{d, 0};
        char command = '\0';
        char previous = '\0';
        Vec2d control{0.0, 0.0};
        Vec2d quadratic{0.0, 0.0};
        bool hasControl = false;
        bool hasQuadratic = false;

        while (s.hasNext()) {
            const char ch = s.peek();
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
                command = s.command();
            } else if (!command) {
                return false;
            }
            const char op = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
            const bool relative = (command != op);
            const Vec2d base = current;

            auto readPair = [&](Vec2d& out) -> bool {
                if (!s.number(out.x) || !s.number(out.y)) return false;
                if (relative) { out.x += base.x; out.y += base.y; }
                return true;
            };

            if (curSeqIdx < 0 && op != 'M') return false;
            if (op == 'M') {
                Vec2d p{};
                if (!readPair(p) || !move(p)) return false;
                command = relative ? 'l' : 'L';
            } else if (op == 'L') {
                Vec2d p{};
                if (!readPair(p) || !emitLine(p)) return false;
            } else if (op == 'H') {
                f64 x = 0.0;
                if (!s.number(x)) return false;
                if (relative) x += base.x;
                if (!emitLine({x, base.y})) return false;
            } else if (op == 'V') {
                f64 y = 0.0;
                if (!s.number(y)) return false;
                if (relative) y += base.y;
                if (!emitLine({base.x, y})) return false;
            } else if (op == 'C') {
                Vec2d a{}, b{}, end{};
                if (!readPair(a) || !readPair(b) || !readPair(end)) return false;
                if (!emit(end, a, b)) return false;
                control = b;
                hasControl = true;
            } else if (op == 'S') {
                Vec2d a = ((previous == 'C' || previous == 'S') && hasControl)
                              ? Vec2d{2.0 * base.x - control.x, 2.0 * base.y - control.y}
                              : base;
                Vec2d b{}, end{};
                if (!readPair(b) || !readPair(end)) return false;
                if (!emit(end, a, b)) return false;
                control = b;
                hasControl = true;
            } else if (op == 'Q' || op == 'T') {
                Vec2d a{};
                if (op == 'Q') {
                    if (!readPair(a)) return false;
                } else {
                    a = ((previous == 'Q' || previous == 'T') && hasQuadratic)
                            ? Vec2d{2.0 * base.x - quadratic.x, 2.0 * base.y - quadratic.y}
                            : base;
                }
                Vec2d end{};
                if (!readPair(end)) return false;
                if (!emit(end, lerp2(base, a, 2.0 / 3.0), lerp2(end, a, 2.0 / 3.0))) return false;
                quadratic = a;
                hasQuadratic = true;
            } else if (op == 'A') {
                f64 rx = 0.0, ry = 0.0, ang = 0.0;
                int large = 0, sweep = 0;
                Vec2d end{};
                if (!s.number(rx) || !s.number(ry) || !s.number(ang) ||
                    !s.flag(large) || !s.flag(sweep) || !readPair(end)) return false;
                if (!emitArc(rx, ry, ang, large, sweep, end)) return false;
            } else if (op == 'Z') {
                if (!closePath()) return false;
                command = '\0';
            } else {
                return false;
            }
            previous = op;
        }
        dropEmptySeq();
        return ok;
    }
};

} // namespace

bool decodeSvgWeb(std::span<const u8> bytes,
                  std::string_view fileName,
                  ParsedSvgScene& out,
                  std::string* outError,
                  const SvgDecodeOptions& options) {
    out = ParsedSvgScene{};
    auto fail = [&](const char* msg) {
        if (outError) *outError = msg;
        return false;
    };
    if (!isValidUtf8(bytes)) return fail("Invalid UTF-8 in SVG");

    std::string_view rawView(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::string cleaned = stripSafeSvgDoctype(rawView);

    XmlDoc doc{};
    if (!parseXmlDom(std::span<const u8>(reinterpret_cast<const u8*>(cleaned.data()), cleaned.size()),
                     doc, outError)) {
        return false;
    }

    const XmlNode& root = doc.nodes[static_cast<size_t>(doc.root)];
    const bool nsOk = options.strictNamespace
                          ? (root.nsUri == kSvgNs)
                          : (root.nsUri.empty() || root.nsUri == kSvgNs);
    if (root.localName != "svg" || !nsOk) return fail("Expected SVG");
    if (root.hasAttr("transform")) return fail("SVG root transforms need baking");

    // Build id -> node index map (document pre-order, first occurrence wins)
    std::unordered_map<std::string, u32> ids;
    {
        std::vector<u32> walk;
        walk.push_back(static_cast<u32>(doc.root));
        while (!walk.empty()) {
            const u32 idx = walk.back();
            walk.pop_back();
            const XmlNode& nd = doc.nodes[idx];
            if (const std::string* idv = nd.findAttr("id")) {
                ids.try_emplace(*idv, idx);
            }
            for (size_t c = nd.children.size(); c > 0; --c) {
                walk.push_back(nd.children[c - 1]);
            }
        }
    }

    // Parse viewBox, width, height, preserveAspectRatio
    constexpr f64 kPxMm = 25.4 / 96.0;
    bool hasVb = false;
    std::array<f64, 4> vb{0.0, 0.0, 0.0, 0.0};
    if (const std::string* vbAttr = root.findAttr("viewBox")) {
        std::vector<f64> nums;
        if (!parseSvgNumberList(*vbAttr, nums) || nums.size() != 4 || nums[2] <= 0.0 || nums[3] <= 0.0) {
            return fail("Invalid SVG viewBox");
        }
        hasVb = true;
        vb = {nums[0], nums[1], nums[2], nums[3]};
    }

    f64 widthMm  = (hasVb ? vb[2] : 300.0) * kPxMm;
    f64 heightMm = (hasVb ? vb[3] : 150.0) * kPxMm;
    if (const std::string* wAttr = root.findAttr("width")) {
        if (!parseSvgPhysicalLength(*wAttr, widthMm)) return fail("Unsupported SVG viewport length");
    }
    if (const std::string* hAttr = root.findAttr("height")) {
        if (!parseSvgPhysicalLength(*hAttr, heightMm)) return fail("Unsupported SVG viewport length");
    }
    const f64 vpW = hasVb ? vb[2] : (widthMm / kPxMm);
    const f64 vpH = hasVb ? vb[3] : (heightMm / kPxMm);

    SvgMat mapping{kPxMm, 0.0, 0.0, kPxMm, 0.0, 0.0};
    if (hasVb) {
        f64 sx = widthMm / vb[2];
        f64 sy = heightMm / vb[3];
        f64 tx = 0.0, ty = 0.0;
        std::string par = "xMidYMid meet";
        if (const std::string* parAttr = root.findAttr("preserveAspectRatio")) par = *parAttr;
        std::vector<std::string_view> tokens;
        {
            std::string_view sv = trimAscii(par);
            size_t p = 0;
            while (p < sv.size()) {
                while (p < sv.size() && isAsciiSpace(sv[p])) ++p;
                const size_t s = p;
                while (p < sv.size() && !isAsciiSpace(sv[p])) ++p;
                if (p > s) tokens.push_back(sv.substr(s, p - s));
            }
        }
        const std::string_view align = tokens.empty() ? std::string_view("xMidYMid") : tokens[0];
        if (align != "none") {
            if (tokens.size() >= 2 && tokens[1] != "meet") return fail("Unsupported SVG aspect ratio");
            f64 ax = -1.0, ay = -1.0;
            if (align.size() == 8 && align[0] == 'x' && align[4] == 'Y') {
                const std::string_view xPart = align.substr(1, 3);
                const std::string_view yPart = align.substr(5, 3);
                if (xPart == "Min") ax = 0.0;
                else if (xPart == "Mid") ax = 0.5;
                else if (xPart == "Max") ax = 1.0;
                if (yPart == "Min") ay = 0.0;
                else if (yPart == "Mid") ay = 0.5;
                else if (yPart == "Max") ay = 1.0;
            }
            if (ax < 0.0 || ay < 0.0) return fail("Unsupported SVG aspect ratio");
            sx = sy = std::min(sx, sy);
            tx = (widthMm - vb[2] * sx) * ax;
            ty = (heightMm - vb[3] * sy) * ay;
        }
        mapping = {sx, 0.0, 0.0, sy, tx - vb[0] * sx, ty - vb[1] * sy};
    }

    // Root name strips trailing .svg (case-insensitive)
    std::string rootName(fileName);
    if (rootName.size() >= 4 && equalsIgnoreCase(std::string_view(rootName).substr(rootName.size() - 4), ".svg")) {
        rootName.resize(rootName.size() - 4);
    }
    if (rootName.empty()) rootName = "SVG";

    std::vector<SvgObject> objects;
    {
        SvgObject rootObj{};
        rootObj.parentIndex = -1;
        rootObj.name        = rootName;
        rootObj.isSpline    = false;
        rootObj.matrix      = {1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 0, 0};
        objects.push_back(std::move(rootObj));
    }

    struct SvgBranch {
        u32 node;
        i32 parent;
        SvgMat matrix;
        std::span<const u32> children;
        bool instance;
        u64 leaves;
    };
    u64 leaves = 0;
    std::vector<SvgBranch> stack;
    std::vector<u8> active(doc.nodes.size());
    ExpansionBudget expansion;
    bool exhausted = false;

    auto isSkippedTag = [](std::string_view k) -> bool {
        return k == "defs" || k == "title" || k == "desc" || k == "metadata" ||
               k == "linearGradient" || k == "radialGradient" || k == "pattern" ||
               k == "clipPath" || k == "mask" || k == "script" || k == "style" ||
               k == "filter" || k == "text" || k == "image" || k == "foreignObject" ||
               k == "symbol";
    };

    auto visit = [&](u32 nodeIdx, i32 parentObjIdx, SvgMat matrix, bool instance) {
        // Reusing an empty group must not expand its entire reference DAG.
        if (active[nodeIdx]) { leaves += active[nodeIdx] == 1; return; }
        if (objects.size() >= INT32_MAX || (instance && !expansion.take(sizeof(SvgObject)))) {
            exhausted = true;
            return;
        }
        const XmlNode& e = doc.nodes[nodeIdx];
        const bool eNsOk = options.strictNamespace
                               ? (e.nsUri == kSvgNs)
                               : (e.nsUri.empty() || e.nsUri == kSvgNs);
        if (!eNsOk) return;

        const std::string_view style = e.findAttr("style") ? std::string_view(*e.findAttr("style")) : std::string_view{};
        if (const std::string* disp = e.findAttr("display"); disp && *disp == "none") return;
        if (const std::string* vis = e.findAttr("visibility"); vis && *vis == "hidden") return;
        if (styleHasDecl(style, "display", "none") || styleHasDecl(style, "visibility", "hidden")) return;

        const std::string_view kind = e.localName;
        if (isSkippedTag(kind) || (kind == "svg" && static_cast<i32>(nodeIdx) != doc.root)) return;

        for (std::string_view attr : {"clip-path", "mask", "filter"}) {
            if (const std::string* v = e.findAttr(attr); v && *v != "none") return;
            if (styleHasDecl(style, attr, "")) return;
        }
        if (styleHasDecl(style, "transform", "")) return;

        SvgMat ownMat{1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
        if (const std::string* tf = e.findAttr("transform")) {
            if (!parseSvgTransformAttr(*tf, ownMat)) return;
        }
        const SvgMat m = svgMul(matrix, ownMat);

        std::string elemName;
        if (const std::string* idAttr = e.findAttr("id"); idAttr && !idAttr->empty()) {
            elemName = *idAttr;
        } else if (const std::string* lbl = e.findAttrNS(kInkscapeNs, "label"); lbl && !lbl->empty()) {
            elemName = *lbl;
        } else {
            elemName = std::string(kind);
        }

        if (kind == "use") {
            const std::string* ref = e.findAttr("href");
            if (!ref) ref = e.findAttrNS(kXlinkNs, "href");
            if (ref && ref->size() > 1 && (*ref)[0] == '#') {
                if (auto it = ids.find(ref->substr(1)); it != ids.end()) {
                    f64 ux = 0.0, uy = 0.0;
                    if (parseSvgShapeLength(e, "x", 0, vpW, vpH, 0.0, ux) &&
                        parseSvgShapeLength(e, "y", 1, vpW, vpH, 0.0, uy)) {
                        active[nodeIdx] = 1;
                        stack.push_back({nodeIdx, parentObjIdx, svgMul(m, {1.0, 0.0, 0.0, 1.0, ux, uy}),
                                         {&it->second, 1}, true, leaves});
                    }
                }
            }
            return;
        }

        if (kind == "svg" || kind == "g" || kind == "a") {
            i32 groupIdx = parentObjIdx;
            if (static_cast<i32>(nodeIdx) != doc.root && options.preserveGroups) {
                groupIdx = static_cast<i32>(objects.size());
                SvgObject gObj{};
                gObj.parentIndex = parentObjIdx;
                gObj.name        = elemName;
                gObj.isSpline    = false;
                objects.push_back(std::move(gObj));
            }
            active[nodeIdx] = 1;
            stack.push_back({nodeIdx, groupIdx, m, e.children, instance, leaves});
            return;
        }

        ++leaves;
        SvgPathBuilder builder(m);
        bool shapeOk = false;

        if (kind == "path") {
            const std::string_view dStr = e.findAttr("d") ? std::string_view(*e.findAttr("d")) : std::string_view{};
            shapeOk = builder.parseD(dStr);
        } else if (kind == "line") {
            f64 x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if (parseSvgShapeLength(e, "x1", 0, vpW, vpH, 0.0, x1) &&
                parseSvgShapeLength(e, "y1", 1, vpW, vpH, 0.0, y1) &&
                parseSvgShapeLength(e, "x2", 0, vpW, vpH, 0.0, x2) &&
                parseSvgShapeLength(e, "y2", 1, vpW, vpH, 0.0, y2)) {
                shapeOk = builder.move({x1, y1}) && builder.emitLine({x2, y2});
                builder.dropEmptySeq();
            }
        } else if (kind == "polyline" || kind == "polygon") {
            std::vector<f64> pts;
            const std::string_view ptsStr = e.findAttr("points") ? std::string_view(*e.findAttr("points")) : std::string_view{};
            if (parseSvgNumberList(ptsStr, pts) && (pts.size() % 2 == 0) && pts.size() >= 4) {
                shapeOk = builder.move({pts[0], pts[1]});
                for (size_t k = 2; shapeOk && k + 1 < pts.size(); k += 2) {
                    shapeOk = builder.emitLine({pts[k], pts[k + 1]});
                }
                if (shapeOk && kind == "polygon") shapeOk = builder.closePath();
                builder.dropEmptySeq();
            }
        } else if (kind == "circle" || kind == "ellipse") {
            f64 cx = 0, cy = 0, rx = 0, ry = 0;
            const bool isCircle = (kind == "circle");
            if (parseSvgShapeLength(e, "cx", 0, vpW, vpH, 0.0, cx) &&
                parseSvgShapeLength(e, "cy", 1, vpW, vpH, 0.0, cy) &&
                parseSvgShapeLength(e, isCircle ? "r" : "rx", isCircle ? 2 : 0, vpW, vpH, 0.0, rx) &&
                (isCircle ? (ry = rx, true) : parseSvgShapeLength(e, "ry", 1, vpW, vpH, 0.0, ry))) {
                if (rx > 0.0 && ry > 0.0) {
                    shapeOk = builder.move({cx + rx, cy}) &&
                              builder.emitArc(rx, ry, 0.0, 1, 1, {cx - rx, cy}) &&
                              builder.emitArc(rx, ry, 0.0, 1, 1, {cx + rx, cy}) &&
                              builder.closePath();
                    builder.dropEmptySeq();
                }
            }
        } else if (kind == "rect") {
            f64 x = 0, y = 0, w = 0, h = 0, rx = 0, ry = 0;
            f64 rxDefault = 0.0;
            bool okLen = parseSvgShapeLength(e, "x", 0, vpW, vpH, 0.0, x) &&
                         parseSvgShapeLength(e, "y", 1, vpW, vpH, 0.0, y) &&
                         parseSvgShapeLength(e, "width", 0, vpW, vpH, 0.0, w) &&
                         parseSvgShapeLength(e, "height", 1, vpW, vpH, 0.0, h);
            if (okLen && !e.hasAttr("rx") && e.hasAttr("ry")) {
                okLen = parseSvgShapeLength(e, "ry", 1, vpW, vpH, 0.0, rxDefault);
            }
            if (okLen) {
                okLen = parseSvgShapeLength(e, "rx", 0, vpW, vpH, rxDefault, rx) &&
                        parseSvgShapeLength(e, "ry", 1, vpW, vpH, rx, ry);
            }
            if (okLen && w > 0.0 && h > 0.0 && rx >= 0.0 && ry >= 0.0) {
                const f64 a = std::min(rx, w * 0.5);
                const f64 b = std::min(ry, h * 0.5);
                if (a > 0.0 && b > 0.0) {
                    shapeOk = builder.move({x + a, y}) &&
                              builder.emitLine({x + w - a, y}) &&
                              builder.emitArc(a, b, 0.0, 0, 1, {x + w, y + b}) &&
                              builder.emitLine({x + w, y + h - b}) &&
                              builder.emitArc(a, b, 0.0, 0, 1, {x + w - a, y + h}) &&
                              builder.emitLine({x + a, y + h}) &&
                              builder.emitArc(a, b, 0.0, 0, 1, {x, y + h - b}) &&
                              builder.emitLine({x, y + b}) &&
                              builder.emitArc(a, b, 0.0, 0, 1, {x + a, y}) &&
                              builder.closePath();
                } else {
                    shapeOk = builder.move({x, y}) &&
                              builder.emitLine({x + w, y}) &&
                              builder.emitLine({x + w, y + h}) &&
                              builder.emitLine({x, y + h}) &&
                              builder.closePath();
                }
                builder.dropEmptySeq();
            }
        }

        if (shapeOk && !builder.cage.segments.empty()) {
            if (instance && !expansion.take(sizeof(SplineSegment) * u64{builder.cage.segments.size()} +
                                             sizeof(SplineVertex) * u64{builder.cage.vertices.size()})) {
                exhausted = true;
                return;
            }
            const auto valid = spline_authoring::validateSpline(builder.cage);
            if (valid.ok) {
                SvgObject sObj{};
                sObj.parentIndex = parentObjIdx;
                sObj.name        = elemName;
                sObj.isSpline    = true;
                sObj.cage        = std::move(builder.cage);
                objects.push_back(std::move(sObj));
            }
        }
    };

    visit(static_cast<u32>(doc.root), 0, mapping, false);
    while (!stack.empty() && !exhausted) {
        auto& branch = stack.back();
        if (branch.children.empty()) {
            active[branch.node] = branch.leaves == leaves ? 2 : 0;
            stack.pop_back();
        } else {
            const u32 child = branch.children.front();
            branch.children = branch.children.subspan(1);
            visit(child, branch.parent, branch.matrix, branch.instance);
        }
    }
    if (exhausted) return fail("SVG reference expansion exceeds available memory");

    bool anySpline = false;
    for (const auto& o : objects) {
        if (o.isSpline) { anySpline = true; break; }
    }
    if (!anySpline) return fail("SVG has no vector contours");

    // Prune empty groups that have no spline descendants
    std::vector<u8> used(objects.size(), 0);
    for (size_t i = 0; i < objects.size(); ++i) {
        if (objects[i].isSpline) used[i] = 1;
    }
    for (size_t i = objects.size(); i > 0; --i) {
        const size_t idx = i - 1;
        if (used[idx] && objects[idx].parentIndex >= 0) {
            used[static_cast<size_t>(objects[idx].parentIndex)] = 1;
        }
    }
    std::vector<i32> remap(objects.size(), -1);
    for (size_t i = 0; i < objects.size(); ++i) {
        if (!used[i]) continue;
        remap[i] = static_cast<i32>(out.objects.size());
        SvgObject obj = std::move(objects[i]);
        obj.parentIndex = (obj.parentIndex >= 0) ? remap[static_cast<size_t>(obj.parentIndex)] : -1;
        out.objects.push_back(std::move(obj));
    }
    return true;
}

// =============================================================================
// 2. Unified 3MF Decoder (ZIP64 + CRC32 + XML DOM + Production Extension)
// =============================================================================

namespace {

constexpr std::string_view k3mfCoreNS = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02";
constexpr std::string_view k3mfProdNS = "http://schemas.microsoft.com/3dmanufacturing/production/2015/06";
constexpr std::string_view k3mfMatNS  = "http://schemas.microsoft.com/3dmanufacturing/material/2015/02";
constexpr std::string_view k3mfRelTyp = "http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel";

bool decodePercentPath(std::string_view in, std::string& out) {
    out.clear();
    out.reserve(in.size());
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%') {
            if (i + 2 >= in.size()) return false;
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi < 0 || lo < 0) return false;
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else {
            out.push_back(in[i]);
        }
    }
    return isValidUtf8(std::span<const u8>(reinterpret_cast<const u8*>(out.data()), out.size()));
}

bool normalizePackagePath(std::string_view path, std::string_view base, std::string& out, std::string* outError) {
    auto fail = [&](const char* msg) {
        if (outError) *outError = msg;
        return false;
    };
    for (char c : path) {
        if (c == '?' || c == '#' || c == '\0') return fail("Invalid package path");
    }
    // Reject URI scheme /^[a-z][a-z\d+.-]*:/i
    if (!path.empty() && ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z'))) {
        size_t k = 1;
        while (k < path.size() && ((path[k] >= 'a' && path[k] <= 'z') || (path[k] >= 'A' && path[k] <= 'Z') ||
                                   (path[k] >= '0' && path[k] <= '9') || path[k] == '+' || path[k] == '.' || path[k] == '-')) {
            ++k;
        }
        if (k < path.size() && path[k] == ':') return fail("Invalid package path");
    }
    std::string decoded;
    if (!decodePercentPath(path, decoded)) return fail("Invalid package path");
    std::string combined = (!path.empty() && path[0] == '/') ? decoded : (std::string(base) + decoded);
    for (char& c : combined) {
        if (c == '\\') c = '/';
    }
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= combined.size()) {
        size_t slash = combined.find('/', pos);
        if (slash == std::string::npos) slash = combined.size();
        const std::string_view seg(combined.data() + pos, slash - pos);
        pos = slash + 1;
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (parts.empty()) return fail("Package path escapes root");
            parts.pop_back();
        } else {
            parts.emplace_back(seg);
        }
    }
    out.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out.push_back('/');
        out.append(parts[i]);
    }
    return true;
}

struct ZipEntryMeta {
    std::string path;
    u16         flags  = 0;
    u16         method = 0;
    u32         crc    = 0;
    u64         packed = 0;
    u64         length = 0;
    u64         offset = 0;
};

struct ZipReader {
    std::span<const u8>                          bytes;
    u64                                          cdStart      = 0;
    ExpansionBudget decoded;
    std::unordered_map<std::string, ZipEntryMeta> entries;

    bool open(std::span<const u8> data, std::string* outError) {
        bytes = data;
        entries.clear();
        decoded = {};
        auto fail = [&](const char* msg) {
            if (outError) *outError = msg;
            return false;
        };
        if (bytes.size() < 22) return fail("Invalid ZIP directory");
        const size_t minOff = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
        size_t eocd = std::string::npos;
        for (size_t p = bytes.size() - 22;; --p) {
            if (readU32LE(bytes.data() + p) == 0x06054B50u &&
                p + 22u + readU16LE(bytes.data() + p + 20) == bytes.size()) {
                eocd = p;
                break;
            }
            if (p == minOff) break;
        }
        if (eocd == std::string::npos) return fail("Invalid ZIP directory");
        const u16 diskNo      = readU16LE(bytes.data() + eocd + 4);
        const u16 cdDiskNo    = readU16LE(bytes.data() + eocd + 6);
        const u16 diskEntries = readU16LE(bytes.data() + eocd + 8);
        const u16 totalEnt    = readU16LE(bytes.data() + eocd + 10);
        const u32 size32      = readU32LE(bytes.data() + eocd + 12);
        const u32 start32     = readU32LE(bytes.data() + eocd + 16);
        if (diskNo != 0 || cdDiskNo != 0 || diskEntries != totalEnt) return fail("Invalid ZIP directory");

        u64 count = totalEnt;
        u64 cdSize = size32;
        u64 start = start32;
        u64 directoryEnd = eocd;

        if (count == 65535u || cdSize == 0xFFFFFFFFu || start == 0xFFFFFFFFu) {
            if (eocd < 20 || readU32LE(bytes.data() + eocd - 20) != 0x07064B50u ||
                readU32LE(bytes.data() + eocd - 16) != 0u ||
                readU32LE(bytes.data() + eocd - 4) != 1u) {
                return fail("Invalid ZIP64 locator");
            }
            const u64 z64Off = readU64LE(bytes.data() + eocd - 12);
            if (z64Off > bytes.size() || bytes.size() - z64Off < 56) return fail("Invalid ZIP64 directory");
            const u8* z = bytes.data() + z64Off;
            if (readU32LE(z) != 0x06064B50u || readU64LE(z + 4) < 44u ||
                readU32LE(z + 16) != 0u || readU32LE(z + 20) != 0u ||
                readU64LE(z + 24) != readU64LE(z + 32)) {
                return fail("Invalid ZIP64 directory");
            }
            directoryEnd = z64Off;
            count        = readU64LE(z + 32);
            cdSize       = readU64LE(z + 40);
            start        = readU64LE(z + 48);
        }

        if (start > directoryEnd || cdSize > directoryEnd - start || count > cdSize / 46) {
            return fail("Unsupported ZIP directory size");
        }
        cdStart = start;

        size_t at = static_cast<size_t>(start);
        const size_t cdEnd = static_cast<size_t>(start + cdSize);
        for (u64 i = 0; i < count; ++i) {
            if (cdEnd - at < 46u || readU32LE(bytes.data() + at) != 0x02014B50u) {
                return fail("Invalid ZIP entry");
            }
            const u16 flags   = readU16LE(bytes.data() + at + 8);
            const u16 method  = readU16LE(bytes.data() + at + 10);
            const u32 crc     = readU32LE(bytes.data() + at + 16);
            u64 packed        = readU32LE(bytes.data() + at + 20);
            u64 length        = readU32LE(bytes.data() + at + 24);
            const u16 nLen    = readU16LE(bytes.data() + at + 28);
            const u16 xLen    = readU16LE(bytes.data() + at + 30);
            const u16 cLen    = readU16LE(bytes.data() + at + 32);
            const u16 dStart  = readU16LE(bytes.data() + at + 34);
            u64 offset        = readU32LE(bytes.data() + at + 42);
            if (static_cast<size_t>(nLen) + xLen + cLen > cdEnd - at - 46u) {
                return fail("Truncated ZIP directory entry");
            }
            if (packed == 0xFFFFFFFFu || length == 0xFFFFFFFFu || offset == 0xFFFFFFFFu) {
                bool found = false;
                size_t p = at + 46u + nLen;
                const size_t xEnd = p + xLen;
                while (p < xEnd) {
                    if (xEnd - p < 4u) return fail("Invalid ZIP extra field");
                    const u16 id = readU16LE(bytes.data() + p);
                    const u16 sz = readU16LE(bytes.data() + p + 2);
                    const size_t lim = p + 4u + sz;
                    if (lim > xEnd) return fail("Invalid ZIP extra extent");
                    if (id == 1u) {
                        size_t q = p + 4u;
                        auto next64 = [&](u64& dst) -> bool {
                            if (lim - q < 8u) return false;
                            dst = readU64LE(bytes.data() + q);
                            q += 8u;
                            return true;
                        };
                        if (length == 0xFFFFFFFFu && !next64(length)) return fail("Truncated ZIP64 entry");
                        if (packed == 0xFFFFFFFFu && !next64(packed)) return fail("Truncated ZIP64 entry");
                        if (offset == 0xFFFFFFFFu && !next64(offset)) return fail("Truncated ZIP64 entry");
                        found = true;
                        break;
                    }
                    p = lim;
                }
                if (!found) return fail("Missing ZIP64 entry");
            }
            if ((flags & 1u) != 0u || (method != 0u && method != 8u) ||
                dStart != 0u ||
                offset > cdStart || packed > cdStart - offset || cdStart - offset - packed < 30u) {
                return fail("Unsupported or truncated ZIP entry");
            }
            const auto nameSpan = bytes.subspan(at + 46u, nLen);
            if (!isValidUtf8(nameSpan)) return fail("Invalid UTF-8 ZIP part name");
            std::string norm;
            if (!normalizePackagePath(std::string_view(reinterpret_cast<const char*>(nameSpan.data()), nameSpan.size()),
                                      "", norm, outError)) {
                return false;
            }
            const std::string key = toLowerCopy(norm);
            if (entries.contains(key)) return fail("Duplicate ZIP part");
            entries.emplace(key, ZipEntryMeta{std::move(norm), flags, method, crc, packed, length, offset});
            at += 46u + nLen + xLen + cLen;
        }
        if (at != cdEnd) return fail("Invalid ZIP directory extent");
        return true;
    }

    bool read(std::string_view path, std::vector<u8>& outData, std::string* outError) {
        outData.clear();
        auto fail = [&](const char* msg) {
            if (outError) *outError = msg;
            return false;
        };
        std::string norm;
        if (!normalizePackagePath(path, "", norm, outError)) return false;
        auto it = entries.find(toLowerCopy(norm));
        if (it == entries.end()) {
            if (outError) *outError = "Missing package part: " + norm;
            return false;
        }
        const ZipEntryMeta& e = it->second;
        if (!decoded.take(e.length)) return fail("Package decoded data limit");

        const size_t off = static_cast<size_t>(e.offset);
        if (cdStart - e.offset < 30u || readU32LE(bytes.data() + off) != 0x04034B50u ||
            readU16LE(bytes.data() + off + 8) != e.method ||
            readU16LE(bytes.data() + off + 6) != e.flags) {
            return fail("Invalid ZIP local header");
        }
        const u16 lName = readU16LE(bytes.data() + off + 26);
        const u16 lExtra = readU16LE(bytes.data() + off + 28);
        const u64 dataFirst = e.offset + 30u + lName + lExtra;
        if (dataFirst > cdStart || e.packed > cdStart - dataFirst) return fail("Invalid ZIP local part");
        const auto localNameSpan = bytes.subspan(off + 30u, lName);
        if (!isValidUtf8(localNameSpan)) return fail("Invalid ZIP local part");
        std::string localNorm;
        if (!normalizePackagePath(std::string_view(reinterpret_cast<const char*>(localNameSpan.data()), localNameSpan.size()),
                                  "", localNorm, outError)) {
            return false;
        }
        if (toLowerCopy(localNorm) != toLowerCopy(e.path)) return fail("Invalid ZIP local part");

        const auto packedSpan = bytes.subspan(static_cast<size_t>(dataFirst), static_cast<size_t>(e.packed));
        if (e.method == 8u) {
            if (!rawDeflateDecompress(packedSpan, outData, e.length == 0u ? 1u : e.length, outError)) {
                return fail("Invalid ZIP deflate payload");
            }
        } else {
            outData.assign(packedSpan.begin(), packedSpan.end());
        }
        if (outData.size() != e.length || crc32(outData) != e.crc) {
            return fail("ZIP CRC or length mismatch");
        }
        return true;
    }
};

std::vector<u32> xmlChildrenNS(const XmlDoc& doc, u32 nodeIdx, std::string_view local, std::string_view ns = k3mfCoreNS) {
    std::vector<u32> out;
    for (u32 c : doc.nodes[nodeIdx].children) {
        if (doc.nodes[c].nsUri == ns && doc.nodes[c].localName == local) out.push_back(c);
    }
    return out;
}

bool parse3mfNumber(const XmlNode& node, std::string_view attr, f64& out) {
    const std::string* p = node.findAttr(attr);
    if (!p) return false;
    std::string_view s = trimAscii(*p);
    if (s.empty()) return false;
    std::string tmp(s);
    char* end = nullptr;
    out = std::strtod(tmp.c_str(), &end);
    return end == tmp.c_str() + tmp.size() && std::isfinite(out);
}

bool parse3mfId(const XmlNode& node, std::string_view attr, i32& out) {
    f64 v = 0.0;
    if (!parse3mfNumber(node, attr, v)) return false;
    if (v < 0.0 || v > 2147483647.0 || v != std::floor(v)) return false;
    out = static_cast<i32>(v);
    return true;
}

std::array<f64, 16> mul4x4(const std::array<f64, 16>& a, const std::array<f64, 16>& b) {
    std::array<f64, 16> r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            f64 s = 0.0;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + row] * b[col * 4 + k];
            r[col * 4 + row] = s;
        }
    }
    return r;
}

bool parse3mfTransformAttr(const XmlNode& node, f64 units, std::array<f64, 12>& outPacked, std::string* outError) {
    std::array<f64, 16> m = {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1};
    if (const std::string* text = node.findAttr("transform")) {
        std::string_view sv = trimAscii(*text);
        std::vector<f64> a;
        size_t pos = 0;
        while (pos < sv.size()) {
            while (pos < sv.size() && isAsciiSpace(sv[pos])) ++pos;
            const size_t s = pos;
            while (pos < sv.size() && !isAsciiSpace(sv[pos])) ++pos;
            if (pos > s) {
                std::string tok(sv.substr(s, pos - s));
                char* end = nullptr;
                const f64 v = std::strtod(tok.c_str(), &end);
                if (end != tok.c_str() + tok.size() || !std::isfinite(v)) {
                    if (outError) *outError = "Invalid 3MF transform";
                    return false;
                }
                a.push_back(v);
            }
        }
        if (a.size() != 12) {
            if (outError) *outError = "Invalid 3MF transform";
            return false;
        }
        for (size_t i = 0; i < 12; ++i) {
            m[(i / 3) * 4 + (i % 3)] = a[i];
        }
    }
    m[12] *= units;
    m[13] *= units;
    m[14] *= units;

    const f64 det = m[0] * (m[5] * m[10] - m[6] * m[9]) -
                    m[4] * (m[1] * m[10] - m[2] * m[9]) +
                    m[8] * (m[1] * m[6] - m[2] * m[5]);
    if (!std::isfinite(det) || std::abs(det) < 1e-18) {
        if (outError) *outError = "Singular 3MF transform";
        return false;
    }

    // Conjugate Z-up -> Y-up: axis * m * inv(axis)
    constexpr std::array<f64, 16> axis    = {1, 0, 0, 0,  0, 0, -1, 0,  0, 1, 0, 0,  0, 0, 0, 1};
    constexpr std::array<f64, 16> axisInv = {1, 0, 0, 0,  0, 0,  1, 0,  0,-1, 0, 0,  0, 0, 0, 1};
    const auto r = mul4x4(mul4x4(axis, m), axisInv);
    outPacked = {r[0], r[1], r[2], r[4], r[5], r[6], r[8], r[9], r[10], r[12], r[13], r[14]};
    for (f64 v : outPacked) {
        if (!std::isfinite(v)) {
            if (outError) *outError = "Non-finite 3MF transform";
            return false;
        }
    }
    return true;
}

bool parse3mfHexColor(std::string_view name, std::string_view hex, ThreeMfMaterial& outMat) {
    if ((hex.size() != 7 && hex.size() != 9) || hex[0] != '#') return false;
    auto hv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    int d[8]{};
    for (size_t i = 1; i < hex.size(); ++i) {
        d[i - 1] = hv(hex[i]);
        if (d[i - 1] < 0) return false;
    }
    const u8 r8 = static_cast<u8>((d[0] << 4) | d[1]);
    const u8 g8 = static_cast<u8>((d[2] << 4) | d[3]);
    const u8 b8 = static_cast<u8>((d[4] << 4) | d[5]);
    const u8 a8 = (hex.size() == 9) ? static_cast<u8>((d[6] << 4) | d[7]) : 255u;

    const f64 r = r8 / 255.0, g = g8 / 255.0, b = b8 / 255.0, a = a8 / 255.0;
    const f64 hi = std::max({r, g, b});
    const f64 lo = std::min({r, g, b});
    const f64 delta = hi - lo;
    const f64 l = (hi + lo) * 0.5;
    f64 h = 0.0;
    if (delta != 0.0) {
        if (hi == r) h = (g - b) / delta + (g < b ? 6.0 : 0.0);
        else if (hi == g) h = (b - r) / delta + 2.0;
        else h = (r - g) / delta + 4.0;
        h *= 60.0;
    }
    const f64 s = (delta != 0.0) ? (delta / (1.0 - std::abs(2.0 * l - 1.0)) * 100.0) : 0.0;

    outMat.name      = std::string(name);
    outMat.h         = h;
    outMat.s         = s;
    outMat.l         = l * 100.0;
    outMat.rough     = 80.0;
    outMat.metal     = 0.0;
    outMat.opac      = (1.0 - a) * 100.0;
    outMat.alphaMode = (a < 1.0) ? 3u : 1u;
    outMat.rgba8     = static_cast<u32>(r8) | (static_cast<u32>(g8) << 8) |
                       (static_cast<u32>(b8) << 16) | (static_cast<u32>(a8) << 24);
    return true;
}

} // namespace

bool decode3mfWeb(std::span<const u8> bytes,
                  Parsed3mfScene& out,
                  std::string* outError) {
    out = Parsed3mfScene{};
    auto fail = [&](const char* msg) {
        if (outError) *outError = msg;
        return false;
    };

    ZipReader zip{};
    if (!zip.open(bytes, outError)) return false;

    std::vector<u8> relsBytes;
    if (!zip.read("_rels/.rels", relsBytes, outError)) return false;
    XmlDoc relsDoc{};
    if (!parseXmlDom(relsBytes, relsDoc, outError)) return false;

    std::string rootTarget;
    size_t targetCount = 0;
    for (u32 c : relsDoc.nodes[static_cast<size_t>(relsDoc.root)].children) {
        const XmlNode& rel = relsDoc.nodes[c];
        if (const std::string* t = rel.findAttr("Type"); t && *t == k3mfRelTyp) {
            ++targetCount;
            if (const std::string* mode = rel.findAttr("TargetMode"); mode && *mode == "External") {
                return fail("3MF needs one internal root model");
            }
            if (const std::string* tgt = rel.findAttr("Target")) rootTarget = *tgt;
        }
    }
    if (targetCount != 1u || rootTarget.empty()) return fail("3MF needs one internal root model");

    struct LoadedModel {
        std::string                                     path;
        XmlDoc                                          doc;
        f64                                             units = 1.0;
        std::unordered_map<i32, u32>                    defs;
        std::unordered_map<i32, std::vector<i32>>       groups;
        std::unordered_map<i32, i32>                    meshCache;
    };
    std::unordered_map<std::string, LoadedModel> models;
    std::unordered_set<std::string> loading;

    auto loadModel = [&](const std::string& path, LoadedModel*& outModel) -> bool {
        if (auto it = models.find(path); it != models.end()) {
            outModel = &it->second;
            return true;
        }
        if (loading.contains(path)) return fail("Cyclic 3MF parts");
        loading.insert(path);

        std::vector<u8> xmlBytes;
        if (!zip.read(path, xmlBytes, outError)) {
            loading.erase(path);
            return false;
        }
        LoadedModel m{};
        m.path = path;
        if (!parseXmlDom(xmlBytes, m.doc, outError)) {
            loading.erase(path);
            return false;
        }
        const XmlNode& root = m.doc.nodes[static_cast<size_t>(m.doc.root)];
        if (root.localName != "model" || root.nsUri != k3mfCoreNS) {
            loading.erase(path);
            return fail("Invalid 3MF model namespace");
        }
        if (const std::string* reqExt = root.findAttr("requiredextensions")) {
            std::string_view sv = trimAscii(*reqExt);
            size_t pos = 0;
            while (pos < sv.size()) {
                while (pos < sv.size() && isAsciiSpace(sv[pos])) ++pos;
                const size_t s = pos;
                while (pos < sv.size() && !isAsciiSpace(sv[pos])) ++pos;
                if (pos > s) {
                    const std::string_view prefix = sv.substr(s, pos - s);
                    std::string uri;
                    if (!m.doc.lookupNamespace(m.doc.root, prefix, uri) ||
                        (uri != k3mfCoreNS && uri != k3mfProdNS && uri != k3mfMatNS)) {
                        loading.erase(path);
                        if (outError) *outError = "Unsupported required 3MF extension: " + std::string(prefix);
                        return false;
                    }
                }
            }
        }
        std::string_view unitStr = "millimeter";
        if (const std::string* u = root.findAttr("unit")) unitStr = *u;
        if (unitStr == "micron") m.units = 0.001;
        else if (unitStr == "millimeter") m.units = 1.0;
        else if (unitStr == "centimeter") m.units = 10.0;
        else if (unitStr == "inch") m.units = 25.4;
        else if (unitStr == "foot") m.units = 304.8;
        else if (unitStr == "meter") m.units = 1000.0;
        else {
            loading.erase(path);
            return fail("Unsupported 3MF unit");
        }

        const auto resNodes = xmlChildrenNS(m.doc, static_cast<u32>(m.doc.root), "resources");
        if (resNodes.size() != 1u) {
            loading.erase(path);
            return fail("Invalid 3MF resources");
        }
        std::unordered_set<i32> allIds;
        for (u32 c : m.doc.nodes[resNodes[0]].children) {
            const XmlNode& e = m.doc.nodes[c];
            if (!e.hasAttr("id")) continue;
            i32 key = 0;
            if (!parse3mfId(e, "id", key) || key == 0 || allIds.contains(key)) {
                loading.erase(path);
                return fail("Duplicate 3MF resource");
            }
            allIds.insert(key);
            if (e.nsUri == k3mfCoreNS && e.localName == "object") {
                m.defs[key] = c;
            } else if ((e.nsUri == k3mfCoreNS && e.localName == "basematerials") ||
                       (e.nsUri == k3mfMatNS && e.localName == "colorgroup")) {
                const bool isBase = (e.localName == "basematerials");
                const auto entries = xmlChildrenNS(m.doc, c, isBase ? "base" : "color", e.nsUri);
                if (!entries.empty()) {
                    std::vector<ThreeMfMaterial> parsedMats;
                    parsedMats.reserve(entries.size());
                    bool groupOk = true;
                    for (size_t i = 0; i < entries.size(); ++i) {
                        const XmlNode& b = m.doc.nodes[entries[i]];
                        const std::string* hex = b.findAttr(isBase ? "displaycolor" : "color");
                        const std::string* nm = b.findAttr("name");
                        const std::string fallbackName = "Color " + std::to_string(i + 1);
                        ThreeMfMaterial mat{};
                        if (!hex || !parse3mfHexColor((nm && !nm->empty()) ? std::string_view(*nm) : std::string_view(fallbackName),
                                                      *hex, mat)) {
                            groupOk = false;
                            break;
                        }
                        parsedMats.push_back(std::move(mat));
                    }
                    if (groupOk) {
                        std::vector<i32> idxs;
                        idxs.reserve(parsedMats.size());
                        for (auto& mat : parsedMats) {
                            idxs.push_back(static_cast<i32>(out.materials.size()));
                            out.materials.push_back(std::move(mat));
                        }
                        m.groups[key] = std::move(idxs);
                    }
                }
            }
        }

        auto [it, _] = models.emplace(path, std::move(m));
        loading.erase(path);
        outModel = &it->second;
        return true;
    };

    auto buildGeometry = [&](LoadedModel& data, i32 key, i32& outMeshIdx, std::string& err) -> bool {
        if (auto it = data.meshCache.find(key); it != data.meshCache.end()) {
            outMeshIdx = it->second;
            return true;
        }
        const u32 objNodeIdx = data.defs.at(key);
        const XmlNode& objNode = data.doc.nodes[objNodeIdx];
        const auto meshNodes = xmlChildrenNS(data.doc, objNodeIdx, "mesh");
        if (meshNodes.size() != 1u) { err = "Invalid 3MF mesh"; return false; }
        const auto vertsNodes = xmlChildrenNS(data.doc, meshNodes[0], "vertices");
        const auto trisNodes  = xmlChildrenNS(data.doc, meshNodes[0], "triangles");
        if (vertsNodes.size() != 1u || trisNodes.size() != 1u) { err = "Invalid 3MF mesh"; return false; }
        const auto points = xmlChildrenNS(data.doc, vertsNodes[0], "vertex");
        const auto faces  = xmlChildrenNS(data.doc, trisNodes[0], "triangle");
        if (points.empty() || faces.empty() || points.size() > UINT32_MAX / 3u || faces.size() > UINT32_MAX / 3u) {
            err = "Invalid 3MF mesh size";
            return false;
        }

        ThreeMfMesh mesh{};
        mesh.positions.resize(points.size() * 3u, 0.0f);
        std::vector<u8> validPoint(points.size(), 0u);
        for (size_t i = 0; i < points.size(); ++i) {
            const XmlNode& v = data.doc.nodes[points[i]];
            f64 vx = 0, vy = 0, vz = 0;
            if (parse3mfNumber(v, "x", vx) && parse3mfNumber(v, "y", vy) && parse3mfNumber(v, "z", vz)) {
                const f64 x = vx * data.units;
                const f64 y = vz * data.units;
                const f64 z = -vy * data.units;
                if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                    std::abs(x) <= kF32MaxD && std::abs(y) <= kF32MaxD && std::abs(z) <= kF32MaxD) {
                    mesh.positions[i * 3u + 0u] = static_cast<f32>(x);
                    mesh.positions[i * 3u + 1u] = static_cast<f32>(y);
                    mesh.positions[i * 3u + 2u] = static_cast<f32>(z);
                    validPoint[i] = 1u;
                }
            }
        }

        i32 objPid = -1, objPindex = 0;
        const bool hasObjPid = objNode.hasAttr("pid") && parse3mfId(objNode, "pid", objPid);
        const bool hasObjPindex = objNode.hasAttr("pindex") && parse3mfId(objNode, "pindex", objPindex);

        mesh.indices.reserve(faces.size() * 3u);
        for (size_t i = 0; i < faces.size(); ++i) {
            const XmlNode& f = data.doc.nodes[faces[i]];
            i32 v0 = 0, v1 = 0, v2 = 0;
            if (!parse3mfId(f, "v1", v0) || !parse3mfId(f, "v2", v1) || !parse3mfId(f, "v3", v2)) continue;
            if (static_cast<size_t>(v0) >= points.size() || static_cast<size_t>(v1) >= points.size() ||
                static_cast<size_t>(v2) >= points.size() ||
                !validPoint[static_cast<size_t>(v0)] || !validPoint[static_cast<size_t>(v1)] ||
                !validPoint[static_cast<size_t>(v2)] || v0 == v1 || v1 == v2 || v2 == v0) {
                continue;
            }
            const u32 faceIdx = static_cast<u32>(mesh.indices.size() / 3u);
            mesh.indices.push_back(static_cast<u32>(v0));
            mesh.indices.push_back(static_cast<u32>(v1));
            mesh.indices.push_back(static_cast<u32>(v2));

            i32 mat = -1;
            {
                i32 pid = -1;
                bool pidOk = false;
                if (f.hasAttr("pid")) pidOk = parse3mfId(f, "pid", pid);
                else if (hasObjPid) { pid = objPid; pidOk = true; }
                i32 pindex = 0;
                bool idxOk = true;
                if (f.hasAttr("p1")) idxOk = parse3mfId(f, "p1", pindex);
                else if (hasObjPindex) pindex = objPindex;
                if (pidOk && idxOk) {
                    if (auto git = data.groups.find(pid); git != data.groups.end()) {
                        if (pindex >= 0 && static_cast<size_t>(pindex) < git->second.size()) {
                            mat = git->second[static_cast<size_t>(pindex)];
                        }
                    }
                }
            }
            if (!mesh.ranges.empty() && mesh.ranges.back().material == mat) {
                ++mesh.ranges.back().count;
            } else {
                mesh.ranges.push_back({faceIdx, 1u, mat});
            }
        }
        if (mesh.indices.empty()) {
            err = "3MF mesh has no valid triangles";
            return false;
        }
        outMeshIdx = static_cast<i32>(out.meshes.size());
        out.meshes.push_back(std::move(mesh));
        data.meshCache[key] = outMeshIdx;
        return true;
    };

    struct Assembly {
        LoadedModel* model;
        const XmlNode* node;
        i32 parent;
        std::vector<u32> items;
        size_t next = 0;
    };
    std::vector<Assembly> stack;
    std::unordered_set<const XmlNode*> trail;
    ExpansionBudget expansion;
    auto enter = [&](LoadedModel& data, i32 key, i32 parentIdx, const std::array<f64, 12>& matrix,
                     std::string_view overrideName, std::string& err) {
        const auto defIt = data.defs.find(key);
        if (defIt == data.defs.end() || trail.contains(&data.doc.nodes[defIt->second])) {
            err = "Invalid 3MF component reference";
            return false;
        }
        const u32 objNodeIdx = defIt->second;
        const XmlNode& e = data.doc.nodes[objNodeIdx];
        const auto meshes = xmlChildrenNS(data.doc, objNodeIdx, "mesh");
        const auto comps  = xmlChildrenNS(data.doc, objNodeIdx, "components");
        if (meshes.size() + comps.size() != 1u) {
            err = "3MF object needs mesh or components";
            return false;
        }

        i32 meshIdx = -1;
        if (!meshes.empty()) {
            if (!buildGeometry(data, key, meshIdx, err)) return false;
        }

        std::string objName;
        if (!overrideName.empty()) objName = std::string(overrideName);
        else if (const std::string* nm = e.findAttr("name"); nm && !nm->empty()) objName = *nm;
        else objName = "Object " + std::to_string(key);

        if (out.objects.size() >= INT32_MAX || !expansion.take(sizeof(ThreeMfObject) + objName.size())) {
            err = "3MF component expansion exceeds available memory";
            return false;
        }
        const i32 myIdx = static_cast<i32>(out.objects.size());
        ThreeMfObject o{};
        o.parentIndex = parentIdx;
        o.name        = std::move(objName);
        o.matrix      = matrix;
        o.meshIndex   = meshIdx;
        out.objects.push_back(std::move(o));

        if (!comps.empty()) {
            auto items = xmlChildrenNS(data.doc, comps[0], "component");
            if (items.empty()) {
                err = "Empty 3MF component group";
                return false;
            }
            trail.insert(&e);
            stack.push_back({&data, &e, myIdx, std::move(items)});
        }
        return true;
    };
    auto visit = [&](LoadedModel& model, i32 key, const std::array<f64, 12>& matrix,
                     std::string_view name, std::string& err) {
        stack.clear();
        trail.clear();
        if (!enter(model, key, -1, matrix, name, err)) return false;
        while (!stack.empty()) {
            auto& group = stack.back();
            if (group.next == group.items.size()) {
                trail.erase(group.node);
                stack.pop_back();
                continue;
            }
            LoadedModel& data = *group.model;
            const u32 cIdx = group.items[group.next++];
            const XmlNode& c = data.doc.nodes[cIdx];
            LoadedModel* childModel = &data;
            if (const std::string* prodPath = c.findAttrNS(k3mfProdNS, "path"); prodPath && !prodPath->empty()) {
                const size_t slash = data.path.rfind('/');
                const std::string_view baseDir = (slash == std::string::npos)
                                                     ? std::string_view{}
                                                     : std::string_view(data.path.data(), slash + 1);
                std::string resolved;
                if (!normalizePackagePath(*prodPath, baseDir, resolved, &err)) {
                    return false;
                }
                if (!loadModel(resolved, childModel)) {
                    err = outError ? *outError : "Failed to load external 3MF part";
                    return false;
                }
            }
            i32 childObjId = 0;
            if (!parse3mfId(c, "objectid", childObjId)) {
                err = "Invalid 3MF index";
                return false;
            }
            std::array<f64, 12> xf{};
            if (!parse3mfTransformAttr(c, data.units, xf, &err)) {
                return false;
            }
            if (!enter(*childModel, childObjId, group.parent, xf, "", err)) return false;
        }
        return true;
    };

    std::string rootNormPath;
    if (!normalizePackagePath(rootTarget, "", rootNormPath, outError)) return false;
    LoadedModel* rootModel = nullptr;
    if (!loadModel(rootNormPath, rootModel)) return false;

    const auto buildNodes = xmlChildrenNS(rootModel->doc, static_cast<u32>(rootModel->doc.root), "build");
    if (buildNodes.size() != 1u) return fail("Invalid 3MF build");

    std::string lastError;
    for (u32 itemIdx : xmlChildrenNS(rootModel->doc, buildNodes[0], "item")) {
        const XmlNode& item = rootModel->doc.nodes[itemIdx];
        const size_t objsBefore = out.objects.size();
        i32 objId = 0;
        std::array<f64, 12> xf{};
        std::string itemErr;
        const std::string* partNum = item.findAttr("partnumber");
        if (!parse3mfId(item, "objectid", objId)) {
            lastError = "Invalid 3MF index";
            continue;
        }
        if (!parse3mfTransformAttr(item, rootModel->units, xf, &itemErr)) {
            lastError = itemErr;
            continue;
        }
        if (!visit(*rootModel, objId, xf, partNum ? std::string_view(*partNum) : std::string_view{}, itemErr)) {
            out.objects.resize(objsBefore);
            lastError = itemErr;
        }
    }

    bool anyMesh = false;
    for (const auto& o : out.objects) {
        if (o.meshIndex >= 0) { anyMesh = true; break; }
    }
    if (!anyMesh) {
        if (outError) *outError = lastError.empty() ? "3MF build has no meshes" : lastError;
        return false;
    }
    return true;
}

} // namespace frame::io
