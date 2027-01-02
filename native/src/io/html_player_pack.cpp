#include "io/html_player_pack.hpp"

#include "core/expansion_budget.hpp"
#include "core/text_encoding.hpp"
#include "io/field_reader.hpp"
#include "io/hash_codec.hpp"
#include "io/uri.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <utility>

namespace frame::io::html_player {

namespace {

constexpr bool isAsciiAlnum(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

constexpr bool startsWithIgnoreCase(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && equalsIgnoreCase(s.substr(0, prefix.size()), prefix);
}

constexpr bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() && equalsIgnoreCase(s.substr(s.size() - suffix.size()), suffix);
}

bool containsIgnoreCase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    const size_t limit = haystack.size() - needle.size();
    for (size_t i = 0; i <= limit; ++i) {
        if (equalsIgnoreCase(haystack.substr(i, needle.size()), needle)) return true;
    }
    return false;
}

// Find closing raw-text tag </tagName (case-insensitive) followed by '>', '/', or ASCII whitespace.
size_t findClosingRawTag(std::string_view src, size_t from, std::string_view tagLower) noexcept {
    const size_t need = 2u + tagLower.size();
    size_t pos = from;
    while (pos + need <= src.size()) {
        const size_t lt = src.find('<', pos);
        if (lt == std::string_view::npos || lt + need > src.size()) return std::string_view::npos;
        if (src[lt + 1] == '/' && equalsIgnoreCase(src.substr(lt + 2, tagLower.size()), tagLower)) {
            const size_t after = lt + need;
            if (after < src.size() && (src[after] == '>' || src[after] == '/' || isAsciiSpace(src[after]))) {
                return lt;
            }
        }
        pos = lt + 1;
    }
    return std::string_view::npos;
}

struct TagAttr {
    std::string      nameLower;
    std::string_view value;
};

// Parse attributes from a single HTML opening tag slice "<tagName ...>".
void parseStartTagAttrs(std::string_view markup, size_t nameEndOffset, std::vector<TagAttr>& outAttrs) {
    outAttrs.clear();
    const size_t n = markup.size();
    size_t p = nameEndOffset;
    while (p < n) {
        while (p < n && isAsciiSpace(markup[p])) ++p;
        if (p >= n || markup[p] == '>') break;
        if (markup[p] == '/') {
            if (p + 1 < n && markup[p + 1] == '>') break;
            ++p;
            continue;
        }
        const size_t k0 = p;
        while (p < n && !isAsciiSpace(markup[p]) && markup[p] != '=' && markup[p] != '>' && markup[p] != '/') ++p;
        const std::string_view rawName = markup.substr(k0, p - k0);
        while (p < n && isAsciiSpace(markup[p])) ++p;
        std::string_view val;
        if (p < n && markup[p] == '=') {
            ++p;
            while (p < n && isAsciiSpace(markup[p])) ++p;
            if (p < n && (markup[p] == '"' || markup[p] == '\'')) {
                const char q = markup[p++];
                const size_t v0 = p;
                const size_t vEnd = markup.find(q, v0);
                if (vEnd == std::string_view::npos) {
                    val = markup.substr(v0);
                    p = n;
                } else {
                    val = markup.substr(v0, vEnd - v0);
                    p = vEnd + 1;
                }
            } else {
                const size_t v0 = p;
                while (p < n && !isAsciiSpace(markup[p]) && markup[p] != '>') ++p;
                val = markup.substr(v0, p - v0);
            }
        }
        if (!rawName.empty()) {
            std::string lower(rawName.size(), '\0');
            for (size_t i = 0; i < rawName.size(); ++i) lower[i] = toLowerAscii(rawName[i]);
            outAttrs.push_back({std::move(lower), val});
        }
    }
}

bool findAttrValue(const std::vector<TagAttr>& attrs, std::string_view nameLower, std::string_view& outVal) noexcept {
    for (const auto& a : attrs) {
        if (a.nameLower == nameLower) {
            outVal = a.value;
            return true;
        }
    }
    return false;
}

bool isInlineResourceUrl(std::string_view url) noexcept {
    return url.empty() || url[0] == '#' || startsWithIgnoreCase(url, "data:") || startsWithIgnoreCase(url, "blob:");
}

// Known MIME types (empty if unrecognized so packDocument can preserve an explicit caller MIME).
std::string_view knownMimeTypeForPath(std::string_view path) noexcept {
    const size_t stop = path.find_first_of("?#");
    if (stop != std::string_view::npos) path = path.substr(0, stop);
    if (endsWithIgnoreCase(path, ".json")) return "application/json";
    if (endsWithIgnoreCase(path, ".js") || endsWithIgnoreCase(path, ".mjs")) return "text/javascript";
    if (endsWithIgnoreCase(path, ".wasm")) return "application/wasm";
    if (endsWithIgnoreCase(path, ".hash")) return "application/x-frame-hash";
    if (endsWithIgnoreCase(path, ".svg")) return "image/svg+xml";
    if (endsWithIgnoreCase(path, ".png")) return "image/png";
    if (endsWithIgnoreCase(path, ".jpg") || endsWithIgnoreCase(path, ".jpeg")) return "image/jpeg";
    if (endsWithIgnoreCase(path, ".webp")) return "image/webp";
    return {};
}

void appendBytes(std::vector<u8>& dst, std::string_view s) {
    if (s.empty()) return;
    const auto* p = reinterpret_cast<const u8*>(s.data());
    dst.insert(dst.end(), p, p + s.size());
}

void appendDecimal(std::string& dst, u64 value) {
    char buf[32];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    if (ec == std::errc{}) dst.append(buf, static_cast<size_t>(ptr - buf));
}

void appendDecimalBytes(std::vector<u8>& dst, u64 value) {
    char buf[32];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    if (ec == std::errc{}) appendBytes(dst, {buf, static_cast<size_t>(ptr - buf)});
}

bool checkedAdd(u64& total, u64 addend) noexcept {
    if (addend > std::numeric_limits<u64>::max() - total) return false;
    total += addend;
    return true;
}

size_t decimalDigits(u64 value) noexcept {
    size_t n = 1;
    while (value >= 10u) {
        value /= 10u;
        ++n;
    }
    return n;
}

} // namespace

std::string_view mimeTypeForPath(std::string_view path) {
    const std::string_view known = knownMimeTypeForPath(path);
    return known.empty() ? std::string_view("application/octet-stream") : known;
}

std::string escapeScriptJson(std::string_view rawJson) {
    std::string out;
    out.reserve(rawJson.size());
    size_t pos = 0;
    while (pos < rawJson.size()) {
        const size_t lt = rawJson.find('<', pos);
        if (lt == std::string_view::npos) {
            out.append(rawJson.substr(pos));
            break;
        }
        out.append(rawJson.substr(pos, lt - pos));
        out.append("\\u003c");
        pos = lt + 1;
    }
    return out;
}

bool validateBootstrapAndPolicy(std::string_view bootstrap, std::string_view policy, std::string* err) {
    auto fail = [&](std::string_view msg) {
        if (err) *err = std::string(msg);
        return false;
    };
    if (!bootstrap.starts_with("function ") || !bootstrap.ends_with('}') ||
        containsIgnoreCase(bootstrap, "</script") ||
        !policy.starts_with("default-src 'none';") ||
        policy.find("connect-src blob: data:;") == std::string_view::npos ||
        policy.find_first_of("<>&\"\\\r\n") != std::string_view::npos) {
        return fail("Missing or invalid HTML Player bootstrap and isolation policy");
    }
    return true;
}

bool inspectTemplate(std::string_view sourceHtml, TemplateInfo& out, std::string* err) {
    out = {};
    if (err) err->clear();
    auto fail = [&](std::string msg) {
        if (err) *err = std::move(msg);
        out = {};
        return false;
    };

    // Validate leading <!doctype html> (case-insensitive) and trailing </html> (case-insensitive).
    size_t docPos = 0;
    while (docPos < sourceHtml.size() && isAsciiSpace(sourceHtml[docPos])) ++docPos;
    if (!startsWithIgnoreCase(sourceHtml.substr(docPos), "<!doctype")) {
        return fail("Incomplete Frame HTML source");
    }
    docPos += 9u;
    if (docPos >= sourceHtml.size() || !isAsciiSpace(sourceHtml[docPos])) {
        return fail("Incomplete Frame HTML source");
    }
    while (docPos < sourceHtml.size() && isAsciiSpace(sourceHtml[docPos])) ++docPos;
    if (!startsWithIgnoreCase(sourceHtml.substr(docPos), "html")) {
        return fail("Incomplete Frame HTML source");
    }
    docPos += 4u;
    while (docPos < sourceHtml.size() && isAsciiSpace(sourceHtml[docPos])) ++docPos;
    if (docPos >= sourceHtml.size() || sourceHtml[docPos] != '>') {
        return fail("Incomplete Frame HTML source");
    }

    size_t tailPos = sourceHtml.size();
    while (tailPos > 0 && isAsciiSpace(sourceHtml[tailPos - 1])) --tailPos;
    if (tailPos < 7u || !equalsIgnoreCase(sourceHtml.substr(tailPos - 7u, 7u), "</html>")) {
        return fail("Incomplete Frame HTML source");
    }

    // Single-pass HTML markup scan: ignore comments, scripts and styles as opaque raw text,
    // find real <head>...</head>, strip <link rel="icon|manifest"> in <head>, reject
    // already-packaged shells and external resource references, and extract bootstrap/CSP markers.
    bool seenHead = false;
    bool seenHeadEnd = false;
    size_t headInsertPos = 0;
    size_t headEndPos = 0;
    std::string_view bootstrap;
    std::string_view policy;
    std::vector<std::pair<size_t, size_t>> removeLinks;
    std::vector<TagAttr> attrs;
    attrs.reserve(8);

    for (size_t cursor = 0; cursor < sourceHtml.size();) {
        const size_t at = sourceHtml.find('<', cursor);
        if (at == std::string_view::npos) break;

        if (sourceHtml.substr(at).starts_with("<!--")) {
            const size_t end = sourceHtml.find("-->", at + 4u);
            if (end == std::string_view::npos) return fail("Unterminated application HTML comment");
            cursor = end + 3u;
            continue;
        }
        if (at + 1u < sourceHtml.size() && (sourceHtml[at + 1u] == '!' || sourceHtml[at + 1u] == '?')) {
            const size_t end = sourceHtml.find('>', at + 2u);
            if (end == std::string_view::npos) return fail("Unterminated application HTML tag");
            cursor = end + 1u;
            continue;
        }
        if (at + 1u < sourceHtml.size() && sourceHtml[at + 1u] == '/') {
            size_t pos = at + 2u;
            while (pos < sourceHtml.size() && (isAsciiAlnum(sourceHtml[pos]) || sourceHtml[pos] == '-')) ++pos;
            std::string closeTag(sourceHtml.substr(at + 2u, pos - (at + 2u)));
            for (char& ch : closeTag) ch = toLowerAscii(ch);
            const size_t end = sourceHtml.find('>', pos);
            if (end == std::string_view::npos) return fail("Unterminated application HTML tag");
            if (closeTag == "head" && seenHead && !seenHeadEnd) {
                seenHeadEnd = true;
                headEndPos = at;
            }
            cursor = end + 1u;
            continue;
        }

        size_t pos = at + 1u;
        while (pos < sourceHtml.size() && (isAsciiAlnum(sourceHtml[pos]) || sourceHtml[pos] == '-')) ++pos;
        if (pos == at + 1u) {
            cursor = at + 1u;
            continue;
        }
        std::string tag(sourceHtml.substr(at + 1u, pos - (at + 1u)));
        for (char& ch : tag) ch = toLowerAscii(ch);

        char quote = 0;
        size_t end = pos;
        for (; end < sourceHtml.size(); ++end) {
            const char ch = sourceHtml[end];
            if (quote) {
                if (ch == quote) quote = 0;
            } else if (ch == '\'' || ch == '"') {
                quote = ch;
            } else if (ch == '>') {
                break;
            }
        }
        if (end == sourceHtml.size()) return fail("Unterminated application HTML tag");

        if (tag == "head" && !seenHead) {
            seenHead = true;
            headInsertPos = end + 1u;
        }

        const bool inHead = seenHead && !seenHeadEnd;
        const bool needAttrs =
            tag == "meta" || tag == "link" || tag == "script" || tag == "img" ||
            tag == "source" || tag == "video" || tag == "audio" || tag == "iframe" ||
            tag == "object" || tag == "embed";

        if (needAttrs) {
            const std::string_view markup = sourceHtml.substr(at, end - at + 1u);
            parseStartTagAttrs(markup, pos - at, attrs);

            std::string_view val;
            if (tag == "meta" && findAttrValue(attrs, "name", val) && equalsIgnoreCase(trimAscii(val), "frame-player")) {
                return fail("Use the original Frame build for HTML Player export");
            }

            std::string_view rel;
            const bool removable =
                tag == "link" && findAttrValue(attrs, "rel", rel) &&
                (equalsIgnoreCase(trimAscii(rel), "icon") || equalsIgnoreCase(trimAscii(rel), "manifest"));

            if (removable && inHead) {
                removeLinks.emplace_back(at, end + 1u);
            } else if (tag != "meta") {
                for (const std::string_view attrName : {"src", "href", "data"}) {
                    if (findAttrValue(attrs, attrName, val) && !isInlineResourceUrl(val)) {
                        return fail("Frame application has an external resource: " + std::string(val));
                    }
                }
            }
        }

        cursor = end + 1u;
        if (tag == "script" || tag == "style") {
            const size_t close = findClosingRawTag(sourceHtml, cursor, tag);
            if (close == std::string_view::npos) return fail("Unterminated application script or style");

            if (tag == "script") {
                const std::string_view script = sourceHtml.substr(cursor, close - cursor);
                constexpr std::string_view kBeginMark = "/*!frame-player-start*/";
                constexpr std::string_view kEndMark   = "/*!frame-player-end*/";
                constexpr std::string_view kCspMark   = "/*!frame-player-csp*/\"";
                const size_t first = script.find(kBeginMark);
                if (first != std::string_view::npos) {
                    const size_t bootStart = first + kBeginMark.size();
                    const size_t last = script.find(kEndMark, bootStart);
                    if (!bootstrap.empty() || last == std::string_view::npos) {
                        return fail("Invalid HTML Player bootstrap");
                    }
                    const size_t afterEnd = last + kEndMark.size();
                    if (script.find(kBeginMark, afterEnd) != std::string_view::npos) {
                        return fail("Invalid HTML Player bootstrap");
                    }
                    const size_t key = script.find(kCspMark, afterEnd);
                    if (key == std::string_view::npos) {
                        return fail("Invalid HTML Player bootstrap");
                    }
                    const size_t valStart = key + kCspMark.size();
                    const size_t valEnd = script.find('"', valStart);
                    if (valEnd == std::string_view::npos) {
                        return fail("Invalid HTML Player policy");
                    }
                    bootstrap = script.substr(bootStart, last - bootStart);
                    policy = script.substr(valStart, valEnd - valStart);
                }
            }

            const size_t closeEnd = sourceHtml.find('>', close);
            if (closeEnd == std::string_view::npos) return fail("Unterminated application script or style");
            cursor = closeEnd + 1u;
        }
    }

    if (!seenHead || !seenHeadEnd || headInsertPos > headEndPos) {
        return fail("Incomplete Frame HTML source: head is missing");
    }

    std::string cleanHead;
    cleanHead.reserve(headEndPos - headInsertPos);
    size_t headCursor = headInsertPos;
    for (const auto& [rmBegin, rmEnd] : removeLinks) {
        if (rmBegin < headCursor || rmEnd > headEndPos) continue;
        cleanHead.append(sourceHtml.substr(headCursor, rmBegin - headCursor));
        headCursor = rmEnd;
    }
    cleanHead.append(sourceHtml.substr(headCursor, headEndPos - headCursor));

    out.headInsertPos = headInsertPos;
    out.headEndPos    = headEndPos;
    out.cleanHead     = std::move(cleanHead);
    out.bootstrap     = std::string(bootstrap);
    out.policy        = std::string(policy);
    return true;
}

bool normalizeResourcePath(std::string_view raw, std::string& outRelPath, std::string& outManifestKey, std::string* err) {
    outRelPath.clear();
    outManifestKey.clear();
    if (err) err->clear();
    auto fail = [&](std::string msg) {
        if (err) *err = std::move(msg);
        outRelPath.clear();
        outManifestKey.clear();
        return false;
    };

    if (raw.empty() || raw[0] == '/' || raw.find_first_of("\\:#") != std::string_view::npos ||
        std::any_of(raw.begin(), raw.end(), [](char c) { return static_cast<unsigned char>(c) < 32u; })) {
        return fail("Invalid embedded resource path: " + std::string(raw));
    }

    const size_t queryPos = raw.find('?');
    const std::string_view pathPart = raw.substr(0, queryPos);
    const std::string_view queryPart = (queryPos != std::string_view::npos && queryPos + 1u < raw.size())
                                           ? raw.substr(queryPos)
                                           : std::string_view{};

    std::string decoded;
    if (!decodeUriComponent(pathPart, decoded)) {
        return fail("Invalid embedded resource path escape: " + std::string(raw));
    }
    if (decoded.empty() || decoded.front() == '/' || decoded.back() == '/' ||
        std::any_of(decoded.begin(), decoded.end(), [](char c) {
            const unsigned char ch = static_cast<unsigned char>(c);
            return ch < 32u || ch == '\\' || ch == ':' || ch == '#';
        })) {
        return fail("Invalid embedded resource path: " + std::string(raw));
    }

    // Portable lexical normalization without <filesystem>, rejecting root escapes.
    std::vector<std::string_view> segments;
    size_t pos = 0;
    while (pos < decoded.size()) {
        const size_t slash = decoded.find('/', pos);
        const size_t end = (slash == std::string::npos) ? decoded.size() : slash;
        const std::string_view seg(decoded.data() + pos, end - pos);
        pos = (slash == std::string::npos) ? decoded.size() : slash + 1u;

        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (segments.empty()) {
                return fail("Invalid embedded resource path escapes application root: " + std::string(raw));
            }
            segments.pop_back();
        } else {
            segments.push_back(seg);
        }
    }
    if (segments.empty()) {
        return fail("Invalid embedded resource path: " + std::string(raw));
    }

    outRelPath.reserve(decoded.size());
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i) outRelPath.push_back('/');
        outRelPath.append(segments[i]);
    }

    constexpr char kHexDigits[] = "0123456789ABCDEF";
    outManifestKey.reserve(outRelPath.size() + queryPart.size());
    for (char c : outRelPath) {
        const unsigned char ch = static_cast<unsigned char>(c);
        const bool unreserved = isAsciiAlnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            outManifestKey.push_back(c);
        } else {
            outManifestKey.push_back('%');
            outManifestKey.push_back(kHexDigits[ch >> 4u]);
            outManifestKey.push_back(kHexDigits[ch & 15u]);
        }
    }
    outManifestKey.append(queryPart);
    return true;
}

bool packDocument(std::string_view sourceHtml,
                  const TemplateInfo& tpl,
                  const PackOptions& opts,
                  std::span<const PackedBlobRef> blobs,
                  std::vector<u8>& outHtml,
                  std::string* err) {
    outHtml.clear();
    if (err) err->clear();
    auto fail = [&](std::string msg) {
        if (err) *err = std::move(msg);
        outHtml.clear();
        return false;
    };

    if (tpl.headInsertPos > tpl.headEndPos || tpl.headEndPos > sourceHtml.size()) {
        return fail("Incomplete Frame HTML source: invalid head bounds");
    }
    if (opts.sceneName.empty()) {
        return fail("Invalid HTML export data: missing scene name");
    }
    if (blobs.empty()) {
        return fail("Invalid HTML export data: missing scene blob");
    }
    if (!blobs[0].path.empty()) {
        return fail("Invalid HTML export data: scene blob path must be empty");
    }

    const std::string_view bootstrap =
        opts.bootstrapOverride.empty() ? std::string_view(tpl.bootstrap) : std::string_view(opts.bootstrapOverride);
    const std::string_view policy =
        opts.policyOverride.empty() ? std::string_view(tpl.policy) : std::string_view(opts.policyOverride);
    if (!validateBootstrapAndPolicy(bootstrap, policy, err)) {
        return false;
    }

    const std::string_view sourceUrl =
        opts.sourceURL.empty() ? std::string_view("https://frame.local/index.html") : std::string_view(opts.sourceURL);
    const std::string_view linksJson =
        opts.linksJson.empty() ? std::string_view("null") : std::string_view(opts.linksJson);

    // Validate, normalize, and deduplicate resource paths before assembling output.
    struct ResolvedBlob {
        std::string         manifestKey;
        std::string_view    mime;
        std::span<const u8> bytes;
    };
    std::vector<ResolvedBlob> resolved;
    resolved.reserve(blobs.size());
    std::unordered_set<std::string> seenKeys;
    seenKeys.reserve(blobs.size());

    for (size_t i = 0; i < blobs.size(); ++i) {
        const auto& blob = blobs[i];
        if (i == 0) {
            const std::string_view mime =
                blob.mime.empty() ? std::string_view("application/x-frame-hash") : std::string_view(blob.mime);
            resolved.push_back({{}, mime, blob.bytes});
            continue;
        }
        std::string relPath;
        std::string manifestKey;
        if (!normalizeResourcePath(blob.path, relPath, manifestKey, err)) {
            return false;
        }
        if (!seenKeys.insert(manifestKey).second) {
            return fail("Duplicate embedded resource: " + blob.path);
        }
        const std::string_view inferred = knownMimeTypeForPath(relPath);
        std::string_view mime;
        if (!inferred.empty()) {
            mime = inferred;
        } else if (!blob.mime.empty()) {
            mime = blob.mime;
        } else {
            mime = "application/octet-stream";
        }
        resolved.push_back({std::move(manifestKey), mime, blob.bytes});
    }

    // Build manifest JSON and escape all literal '<' characters so script closing is impossible.
    std::string rawMetadata;
    rawMetadata.reserve(128u + opts.sceneName.size() + sourceUrl.size() + linksJson.size() + resolved.size() * 64u);
    rawMetadata.append("{\"name\":");
    unicode::appendJsonEscaped(rawMetadata, opts.sceneName);
    rawMetadata.append(",\"sourceURL\":");
    unicode::appendJsonEscaped(rawMetadata, sourceUrl);
    rawMetadata.append(",\"links\":");
    rawMetadata.append(linksJson);
    rawMetadata.append(",\"files\":[");
    for (size_t i = 0; i < resolved.size(); ++i) {
        if (i) rawMetadata.push_back(',');
        rawMetadata.append("{\"path\":");
        if (i == 0) {
            rawMetadata.append("null");
        } else {
            unicode::appendJsonEscaped(rawMetadata, resolved[i].manifestKey);
        }
        rawMetadata.append(",\"type\":");
        unicode::appendJsonEscaped(rawMetadata, resolved[i].mime);
        rawMetadata.append(",\"size\":");
        appendDecimal(rawMetadata, static_cast<u64>(resolved[i].bytes.size()));
        rawMetadata.push_back('}');
    }
    rawMetadata.append("]}");
    const std::string metadata = escapeScriptJson(rawMetadata);

    constexpr std::string_view kMetaPart1 =
        "\n<meta charset=\"utf-8\">\n<meta name=\"frame-player\" content=\"1\">\n"
        "<meta http-equiv=\"Content-Security-Policy\" content=\"";
    constexpr std::string_view kMetaPart2 =
        "\">\n<link rel=\"icon\" href=\"data:,\">\n"
        "<script id=\"frame-player-manifest\" type=\"application/json\">";
    constexpr std::string_view kEndScriptNl = "</script>\n";
    constexpr std::string_view kChunkOpen   = "<script type=\"application/octet-stream\" data-frame-player-bytes=\"";
    constexpr std::string_view kChunkMid    = "\">";
    constexpr std::string_view kBootOpen    = "<script>(";
    constexpr std::string_view kBootClose   = ")();</script>\n";

    // Compute exact final byte count with overflow checking before reserving outHtml.
    u64 totalBytes = 0;
    const u64 tailLen = static_cast<u64>(sourceHtml.size() - tpl.headEndPos);
    bool sizeOk =
        checkedAdd(totalBytes, tpl.headInsertPos) &&
        checkedAdd(totalBytes, kMetaPart1.size()) &&
        checkedAdd(totalBytes, policy.size()) &&
        checkedAdd(totalBytes, kMetaPart2.size()) &&
        checkedAdd(totalBytes, metadata.size()) &&
        checkedAdd(totalBytes, kEndScriptNl.size()) &&
        checkedAdd(totalBytes, kBootOpen.size()) &&
        checkedAdd(totalBytes, bootstrap.size()) &&
        checkedAdd(totalBytes, kBootClose.size()) &&
        checkedAdd(totalBytes, tpl.cleanHead.size()) &&
        checkedAdd(totalBytes, tailLen);

    for (size_t i = 0; sizeOk && i < resolved.size(); ++i) {
        const size_t dataSize = resolved[i].bytes.size();
        const u64 indexDigits = decimalDigits(static_cast<u64>(i));
        const u64 perChunkOverhead = kChunkOpen.size() + indexDigits + kChunkMid.size() + kEndScriptNl.size();
        for (size_t offset = 0; offset < dataSize; offset += kChunkBytes) {
            const size_t chunkSize = std::min(kChunkBytes, dataSize - offset);
            const u64 b64Len = (static_cast<u64>(chunkSize) + 2u) / 3u * 4u;
            if (!checkedAdd(totalBytes, perChunkOverhead) || !checkedAdd(totalBytes, b64Len)) {
                sizeOk = false;
                break;
            }
        }
    }
    if (!sizeOk) {
        return fail("HTML Player output exceeds addressable storage");
    }

    ExpansionBudget budget = ExpansionBudget::forRequest(totalBytes);
    if (!budget.reserve(outHtml, totalBytes)) {
        return fail("Insufficient storage for HTML Player output");
    }

    appendBytes(outHtml, sourceHtml.substr(0, tpl.headInsertPos));
    appendBytes(outHtml, kMetaPart1);
    appendBytes(outHtml, policy);
    appendBytes(outHtml, kMetaPart2);
    appendBytes(outHtml, metadata);
    appendBytes(outHtml, kEndScriptNl);

    for (size_t i = 0; i < resolved.size(); ++i) {
        const std::span<const u8> data = resolved[i].bytes;
        for (size_t offset = 0; offset < data.size(); offset += kChunkBytes) {
            const size_t chunkSize = std::min(kChunkBytes, data.size() - offset);
            const std::string b64 = hash::encodeBase64(data.subspan(offset, chunkSize));
            if (b64.empty()) {
                return fail("Cannot encode HTML Player resource block");
            }
            appendBytes(outHtml, kChunkOpen);
            appendDecimalBytes(outHtml, static_cast<u64>(i));
            appendBytes(outHtml, kChunkMid);
            appendBytes(outHtml, b64);
            appendBytes(outHtml, kEndScriptNl);
        }
    }

    appendBytes(outHtml, kBootOpen);
    appendBytes(outHtml, bootstrap);
    appendBytes(outHtml, kBootClose);
    appendBytes(outHtml, tpl.cleanHead);
    appendBytes(outHtml, sourceHtml.substr(tpl.headEndPos));
    return true;
}

} // namespace frame::io::html_player
