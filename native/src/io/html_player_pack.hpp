#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::io::html_player {

// Chunk size for embedded base64 octet-stream script blocks (192 KiB, multiple of 3).
inline constexpr size_t kChunkBytes = 192u * 1024u;

struct TemplateInfo {
    size_t      headInsertPos = 0; // Byte offset immediately after '<head...>'
    size_t      headEndPos    = 0; // Byte offset of '</head>'
    std::string cleanHead;         // Head inner HTML with icon/manifest <link> tags stripped
    std::string bootstrap;         // Extracted /*!frame-player-start*/.../*!frame-player-end*/ (may be empty for synthetic fixtures)
    std::string policy;            // Extracted /*!frame-player-csp*/"..." (may be empty for synthetic fixtures)
};

struct PackedBlobRef {
    std::string         path;      // Empty for scene blob (index 0); relative path for resource blobs (index >= 1)
    std::string         mime;      // Optional MIME override; empty infers via mimeTypeForPath
    std::span<const u8> bytes;     // Borrowed binary payload
};

struct PackOptions {
    std::string sceneName;
    std::string sourceURL = "https://frame.local/index.html";
    std::string linksJson = "null"; // Pre-encoded JSON value or "null"
    std::string bootstrapOverride;  // Optional override when template has no embedded bootstrap markers
    std::string policyOverride;     // Optional override when template has no embedded CSP marker
};

// Validates an HTML application shell template (case-insensitive <!doctype html>, </html>,
// <head...>, </head>), rejects already-packaged meta[name="frame-player"] documents, rejects
// external src/href/data references outside data:/blob:/#, strips <link rel="icon|manifest">
// inside <head>, and extracts embedded bootstrap/CSP markers when present.
bool inspectTemplate(std::string_view sourceHtml, TemplateInfo& out, std::string* err = nullptr);

// Validates the bootstrap function and CSP isolation policy required for packaging.
bool validateBootstrapAndPolicy(std::string_view bootstrap, std::string_view policy, std::string* err = nullptr);

// Returns the canonical MIME type for a resource path (stripping any query string).
std::string_view mimeTypeForPath(std::string_view path);

// Validates and normalizes an application-relative resource path:
// - Rejects empty paths, leading '/', backslashes, ':', '#', control chars, invalid % escapes, and '..' escapes.
// - outRelPath receives the decoded, lexically normalized UTF-8 relative path (without query string).
// - outManifestKey receives the canonical percent-encoded manifest key preserving any query string.
bool normalizeResourcePath(std::string_view raw, std::string& outRelPath, std::string& outManifestKey, std::string* err = nullptr);

// Escapes literal '<' characters as "\u003c" so JSON embedded inside <script> cannot close the tag.
std::string escapeScriptJson(std::string_view rawJson);

// Packages sourceHtml + inspected TemplateInfo + scene/resource blobs into a standalone HTML Player document.
// Index 0 of blobs must be the scene HASH blob (with empty path); indices >= 1 are embedded resources.
bool packDocument(std::string_view sourceHtml,
                  const TemplateInfo& tpl,
                  const PackOptions& opts,
                  std::span<const PackedBlobRef> blobs,
                  std::vector<u8>& outHtml,
                  std::string* err = nullptr);

} // namespace frame::io::html_player
