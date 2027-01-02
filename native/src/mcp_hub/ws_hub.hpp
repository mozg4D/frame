#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "mcp_json.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace frame::mcp {

constexpr std::uint16_t kDefaultHubPort = 38450;
constexpr std::uint16_t kMaxHubPortOffset = 10;

struct TargetInfo {
    std::string id;
    std::string kind;   // "native" | "pwa"
    std::string name;   // e.g. "meltus8.hash"
    std::string file;   // e.g. "C:\\melttus\\meltus8.hash"
    std::int64_t pid = 0;
    bool focused = false;
    std::int64_t lastFocusedMs = 0;
    std::int64_t connectedAtMs = 0;
};

namespace net {

inline std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline std::string trimAscii(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    std::size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

inline bool isValidPort(std::string_view port) noexcept {
    if (port.empty() || port.size() > 5u || port[0] == '0') return false;
    unsigned v = 0u;
    for (char c : port) {
        if (c < '0' || c > '9') return false;
        v = v * 10u + static_cast<unsigned>(c - '0');
    }
    return v >= 1u && v <= 65535u;
}

inline bool matchesHostWithOptionalPort(std::string_view s, std::string_view prefix) noexcept {
    if (s == prefix) return true;
    if (s.size() > prefix.size() + 1u && s.starts_with(prefix) && s[prefix.size()] == ':') {
        return isValidPort(s.substr(prefix.size() + 1u));
    }
    return false;
}

inline bool isAllowedAttachOrigin(std::string_view origin) {
    if (origin.empty()) return true; // Native Frame.exe client
    const std::string low = toLowerAscii(origin);
    if (low == "https://mozg4d.github.io") return true;
    return matchesHostWithOptionalPort(low, "http://localhost") ||
           matchesHostWithOptionalPort(low, "https://localhost") ||
           matchesHostWithOptionalPort(low, "http://127.0.0.1") ||
           matchesHostWithOptionalPort(low, "https://127.0.0.1") ||
           matchesHostWithOptionalPort(low, "http://[::1]") ||
           matchesHostWithOptionalPort(low, "https://[::1]");
}

inline bool isLoopbackHost(std::string_view host) {
    if (host.empty()) return true;
    const std::string low = toLowerAscii(host);
    return matchesHostWithOptionalPort(low, "127.0.0.1") ||
           matchesHostWithOptionalPort(low, "localhost") ||
           matchesHostWithOptionalPort(low, "[::1]");
}

inline std::string base64Encode(const std::uint8_t* data, std::size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0u;
        const std::uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0u;
        const std::uint32_t trip = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(trip >> 18) & 0x3Fu]);
        out.push_back(kTbl[(trip >> 12) & 0x3Fu]);
        out.push_back((i + 1 < len) ? kTbl[(trip >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2 < len) ? kTbl[trip & 0x3Fu] : '=');
    }
    return out;
}

inline void sha1Digest(std::span<const std::uint8_t> data, std::uint8_t out[20]) {
    std::uint32_t h[5] = {
        0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u
    };
    auto processBlock = [&](const std::uint8_t* block) {
        std::uint32_t w[80];
        for (std::size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4u + 0u]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4u + 1u]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4u + 2u]) << 8)  |
                   static_cast<std::uint32_t>(block[i * 4u + 3u]);
        }
        for (std::size_t i = 16u; i < 80u; ++i) {
            w[i] = std::rotl(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (std::size_t t = 0; t < 80u; ++t) {
            std::uint32_t f = 0, k = 0;
            if (t < 20u) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (t < 40u) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (t < 60u) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const std::uint32_t temp = std::rotl(a, 5) + f + e + k + w[t];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = temp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    };

    std::size_t pos = 0;
    while (data.size() - pos >= 64u) {
        processBlock(data.data() + pos);
        pos += 64u;
    }

    std::uint8_t tail[128]{};
    const std::size_t rem = data.size() - pos;
    if (rem > 0u) std::memcpy(tail, data.data() + pos, rem);
    tail[rem] = 0x80u;
    const std::size_t tailLen = (rem < 56u) ? 64u : 128u;
    const std::uint64_t bitLen = static_cast<std::uint64_t>(data.size()) << 3;
    for (std::size_t i = 0; i < 8u; ++i) {
        tail[tailLen - 8u + i] = static_cast<std::uint8_t>((bitLen >> (56u - i * 8u)) & 0xFFu);
    }
    processBlock(tail);
    if (tailLen == 128u) processBlock(tail + 64u);

    for (std::size_t i = 0; i < 5u; ++i) {
        out[i * 4u + 0u] = static_cast<std::uint8_t>((h[i] >> 24) & 0xFFu);
        out[i * 4u + 1u] = static_cast<std::uint8_t>((h[i] >> 16) & 0xFFu);
        out[i * 4u + 2u] = static_cast<std::uint8_t>((h[i] >> 8) & 0xFFu);
        out[i * 4u + 3u] = static_cast<std::uint8_t>(h[i] & 0xFFu);
    }
}

inline bool computeWsAcceptKey(std::string_view secKey, std::string& outAccept) {
    const std::string input = std::string(secKey) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::uint8_t digest[20]{};
    sha1Digest(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(input.data()), input.size()), digest);
    outAccept = base64Encode(digest, sizeof(digest));
    return true;
}

inline bool sendAll(SOCKET sock, const void* buf, std::size_t len) {
    const char* p = static_cast<const char*>(buf);
    std::size_t sent = 0;
    while (sent < len) {
        const int n = ::send(sock, p + sent, static_cast<int>(std::min<std::size_t>(len - sent, 65536)), 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

inline bool recvExact(SOCKET sock, void* buf, std::size_t len) {
    char* p = static_cast<char*>(buf);
    std::size_t got = 0;
    while (got < len) {
        const int n = ::recv(sock, p + got, static_cast<int>(std::min<std::size_t>(len - got, 65536)), 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return true;
}

inline bool sendWsFrame(SOCKET sock, std::uint8_t opcode, std::string_view payload) {
    std::vector<std::uint8_t> hdr;
    hdr.reserve(10);
    hdr.push_back(static_cast<std::uint8_t>(0x80u | (opcode & 0x0Fu))); // FIN=1
    const std::size_t n = payload.size();
    if (n <= 125u) {
        hdr.push_back(static_cast<std::uint8_t>(n));
    } else if (n <= 65535u) {
        hdr.push_back(126u);
        hdr.push_back(static_cast<std::uint8_t>((n >> 8) & 0xFFu));
        hdr.push_back(static_cast<std::uint8_t>(n & 0xFFu));
    } else {
        hdr.push_back(127u);
        const std::uint64_t len64 = static_cast<std::uint64_t>(n);
        for (int shift = 56; shift >= 0; shift -= 8) {
            hdr.push_back(static_cast<std::uint8_t>((len64 >> shift) & 0xFFu));
        }
    }
    if (!sendAll(sock, hdr.data(), hdr.size())) return false;
    return n == 0 || sendAll(sock, payload.data(), n);
}

inline bool recvWsMessage(SOCKET sock, std::uint8_t& outOpcode, std::string& outPayload, std::size_t maxBytes = 64u * 1024u * 1024u) {
    outPayload.clear();
    outOpcode = 0;
    bool started = false;

    while (true) {
        std::uint8_t h[2]{};
        if (!recvExact(sock, h, 2)) return false;

        const bool fin = (h[0] & 0x80u) != 0;
        const std::uint8_t opcode = h[0] & 0x0Fu;
        const bool masked = (h[1] & 0x80u) != 0;
        std::uint64_t plen = h[1] & 0x7Fu;

        if (plen == 126u) {
            std::uint8_t ext[2]{};
            if (!recvExact(sock, ext, 2)) return false;
            plen = (static_cast<std::uint64_t>(ext[0]) << 8) | ext[1];
        } else if (plen == 127u) {
            std::uint8_t ext[8]{};
            if (!recvExact(sock, ext, 8)) return false;
            plen = 0;
            for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
        }

        if (plen > maxBytes || outPayload.size() + plen > maxBytes) return false;

        std::uint8_t maskKey[4]{};
        if (masked && !recvExact(sock, maskKey, 4)) return false;

        std::string chunk(static_cast<std::size_t>(plen), '\0');
        if (plen > 0 && !recvExact(sock, chunk.data(), static_cast<std::size_t>(plen))) return false;
        if (masked) {
            for (std::size_t i = 0; i < chunk.size(); ++i) {
                chunk[i] = static_cast<char>(static_cast<std::uint8_t>(chunk[i]) ^ maskKey[i & 3u]);
            }
        }

        // Control frames may be interleaved
        if (opcode == 0x8u) { // Close
            sendWsFrame(sock, 0x8u, "");
            return false;
        }
        if (opcode == 0x9u) { // Ping -> Pong
            sendWsFrame(sock, 0xAu, chunk);
            continue;
        }
        if (opcode == 0xAu) { // Pong
            continue;
        }

        if (!started) {
            outOpcode = opcode;
            started = true;
        }
        outPayload += chunk;
        if (fin) return true;
    }
}

struct HttpRequest {
    std::string method;
    std::string path;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

inline bool readHttpRequest(SOCKET sock, HttpRequest& req) {
    std::string buf;
    buf.reserve(4096);
    std::size_t hdrEnd = std::string::npos;
    char tmp[4096];

    while (hdrEnd == std::string::npos) {
        const int n = ::recv(sock, tmp, sizeof(tmp), 0);
        if (n <= 0) return false;
        buf.append(tmp, static_cast<std::size_t>(n));
        hdrEnd = buf.find("\r\n\r\n");
        if (buf.size() > 65536 && hdrEnd == std::string::npos) return false;
    }

    const std::string_view head(buf.data(), hdrEnd);
    const std::size_t firstLineEnd = head.find("\r\n");
    const std::string_view reqLine = (firstLineEnd == std::string_view::npos) ? head : head.substr(0, firstLineEnd);
    const std::size_t sp1 = reqLine.find(' ');
    if (sp1 == std::string_view::npos) return false;
    const std::size_t sp2 = reqLine.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) return false;

    req.method = std::string(reqLine.substr(0, sp1));
    req.path = std::string(reqLine.substr(sp1 + 1, sp2 - sp1 - 1));
    if (const std::size_t q = req.path.find('?'); q != std::string::npos) req.path.resize(q);

    req.headers.clear();
    if (firstLineEnd != std::string_view::npos) {
        std::size_t linePos = firstLineEnd + 2;
        while (linePos < head.size()) {
            std::size_t next = head.find("\r\n", linePos);
            const std::string_view line = (next == std::string_view::npos)
                ? head.substr(linePos)
                : head.substr(linePos, next - linePos);
            if (const std::size_t col = line.find(':'); col != std::string_view::npos) {
                req.headers[toLowerAscii(trimAscii(line.substr(0, col)))] = trimAscii(line.substr(col + 1));
            }
            if (next == std::string_view::npos) break;
            linePos = next + 2;
        }
    }

    std::size_t contentLen = 0;
    if (auto it = req.headers.find("content-length"); it != req.headers.end()) {
        contentLen = static_cast<std::size_t>(std::strtoull(it->second.c_str(), nullptr, 10));
    }
    if (contentLen > 64u * 1024u * 1024u) return false;

    req.body = buf.substr(hdrEnd + 4);
    if (req.body.size() < contentLen) {
        const std::size_t need = contentLen - req.body.size();
        const std::size_t oldSz = req.body.size();
        req.body.resize(contentLen);
        if (!recvExact(sock, req.body.data() + oldSz, need)) return false;
    } else if (req.body.size() > contentLen) {
        req.body.resize(contentLen);
    }
    return true;
}

inline void sendHttpResponse(SOCKET sock, int status, std::string_view statusText,
                             std::string_view contentType, std::string_view body,
                             std::string_view extraHeaders = {}) {
    std::string resp = "HTTP/1.1 " + std::to_string(status) + " " + std::string(statusText) + "\r\n";
    resp += "Content-Type: " + std::string(contentType) + "\r\n";
    resp += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    resp += "Access-Control-Allow-Private-Network: true\r\n";
    resp += "Connection: close\r\n";
    if (!extraHeaders.empty()) resp += std::string(extraHeaders);
    resp += "\r\n";
    sendAll(sock, resp.data(), resp.size());
    if (!body.empty()) sendAll(sock, body.data(), body.size());
}

// Synchronous loopback HTTP POST client used when a secondary stdio `frame-hub.exe`
// proxies MCP calls to an already-running leader Hub on 127.0.0.1:<port>.
inline bool httpPostLoopback(std::uint16_t port, std::string_view path, std::string_view body,
                             std::string& outBody, int& outStatus) {
    outBody.clear();
    outStatus = 0;
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    DWORD timeoutMs = 60000;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        return false;
    }

    std::string req = "POST " + std::string(path) + " HTTP/1.1\r\n";
    req += "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
    req += "Content-Type: application/json\r\n";
    req += "Accept: application/json\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "Connection: close\r\n\r\n";
    req += body;

    if (!sendAll(s, req.data(), req.size())) {
        ::closesocket(s);
        return false;
    }

    std::string resp;
    char tmp[4096];
    for (;;) {
        const int n = ::recv(s, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        resp.append(tmp, static_cast<std::size_t>(n));
    }
    ::closesocket(s);

    const std::size_t hdrEnd = resp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) return false;
    const std::size_t sp1 = resp.find(' ');
    if (sp1 != std::string::npos) outStatus = std::atoi(resp.c_str() + sp1 + 1);
    outBody = resp.substr(hdrEnd + 4);
    return true;
}

inline bool probeHubHealth(std::uint16_t port) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    DWORD timeoutMs = 400;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    bool ok = false;
    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        const char* req = "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        if (sendAll(s, req, std::strlen(req))) {
            // The server writes headers and JSON separately. TCP can split
            // either write. Read the bounded health reply through clean EOF.
            char buf[4096];
            size_t used = 0;
            while (used < sizeof(buf)) {
                const int n = ::recv(s, buf + used, static_cast<int>(sizeof(buf) - used), 0);
                if (n < 0) break;
                if (n == 0) {
                    const std::string_view response(buf, used);
                    const auto body = response.find("\r\n\r\n");
                    Json h;
                    ok = response.starts_with("HTTP/1.1 200 ") && body != response.npos &&
                         parseJson(response.substr(body + 4), h) && h.isObject() &&
                         h.getString("service") == "frame-hub" && h.getBool("ok", false) &&
                         h.getNumber("port", 0) == port;
                    break;
                }
                used += static_cast<size_t>(n);
            }
        }
    }
    ::closesocket(s);
    return ok;
}

inline std::filesystem::path getHubDiscoveryPath() {
    if (const char* la = std::getenv("LOCALAPPDATA"); la && *la) {
        return std::filesystem::path(la) / "Frame" / "hub.json";
    }
    return std::filesystem::temp_directory_path() / "frame_hub.json";
}

inline void writeHubDiscoveryFile(std::uint16_t port) {
    const auto p = getHubDiscoveryPath();
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    Json j = Json::makeObject();
    j.set("service", Json::makeString("frame-hub"));
    j.set("port", Json::makeInt(port));
    j.set("pid", Json::makeInt(static_cast<std::int64_t>(::GetCurrentProcessId())));
    j.set("mcpUrl", Json::makeString("http://127.0.0.1:" + std::to_string(port) + "/mcp"));
    j.set("attachUrl", Json::makeString("ws://127.0.0.1:" + std::to_string(port) + "/attach"));
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (f.is_open()) {
        const std::string s = dumpJson(j, 2) + "\n";
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
}

} // namespace net

class FrameHubServer {
public:
    using McpHandler = std::function<std::string(std::string_view requestJson)>;

    ~FrameHubServer() { stop(); }

    void setMcpHandler(McpHandler fn) { mcpHandler_ = std::move(fn); }

    // Default launch keeps the standard election range. An explicit port
    // limits a private profile to one loopback endpoint. Zero asks Windows
    // for a free port so a test cannot take over a running user's Hub.
    bool startOrDetectExisting(std::uint16_t& outPort, bool& outIsLeader,
                               std::optional<std::uint16_t> requested = std::nullopt) {
        outIsLeader = false;
        const auto start = requested.value_or(kDefaultHubPort);
        const auto last = requested ? 0 : kMaxHubPortOffset;
        for (std::uint16_t offset = 0; offset <= last; ++offset) {
            auto port = static_cast<std::uint16_t>(start + offset);
            SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == INVALID_SOCKET) return false;

            // Do NOT set SO_REUSEADDR on Windows — we want exclusive leader election!
            int excl = 1;
            ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

            if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && ::listen(s, SOMAXCONN) == 0) {
                if (!port) {
                    int len = sizeof(addr);
                    if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
                        ::closesocket(s);
                        return false;
                    }
                    port = ntohs(addr.sin_port);
                }
                listenSock_ = s;
                port_ = port;
                running_.store(true);
                outPort = port;
                outIsLeader = true;
                net::writeHubDiscoveryFile(port);
                acceptThread_ = std::thread([this]() { acceptLoop(); });
                return true;
            }
            ::closesocket(s);

            // Check if an existing Frame Hub is already healthy on this port
            if (port && net::probeHubHealth(port)) {
                outPort = port;
                outIsLeader = false;
                return true;
            }
        }
        return false;
    }

    void stop() {
        running_.store(false);
        if (listenSock_ != INVALID_SOCKET) {
            ::closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
        if (acceptThread_.joinable()) acceptThread_.join();
        std::vector<std::shared_ptr<TargetConn>> conns;
        {
            std::lock_guard<std::mutex> lk(mu_);
            conns.reserve(targets_.size());
            for (auto& [id, conn] : targets_) if (conn) conns.push_back(std::move(conn));
            targets_.clear();
        }
        for (const auto& conn : conns) {
            std::lock_guard<std::mutex> slk(conn->sendMu);
            if (conn->sock != INVALID_SOCKET) {
                ::closesocket(conn->sock);
                conn->sock = INVALID_SOCKET;
            }
        }
        std::vector<std::shared_ptr<PendingCall>> remaining;
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            remaining.reserve(pending_.size());
            for (auto& [id, p] : pending_) if (p) remaining.push_back(std::move(p));
            pending_.clear();
        }
        for (const auto& p : remaining) {
            std::lock_guard<std::mutex> plk(p->mu);
            if (!p->done) {
                p->ok = false;
                p->error = "Frame Hub stopped while request was in flight.";
                p->done = true;
                p->cv.notify_all();
            }
        }
    }

    std::uint16_t port() const { return port_; }

    std::vector<TargetInfo> listTargets() const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<TargetInfo> out;
        out.reserve(targets_.size());
        for (const auto& [id, conn] : targets_) {
            out.push_back(conn->info);
        }
        std::sort(out.begin(), out.end(), [](const TargetInfo& a, const TargetInfo& b) {
            if (a.focused != b.focused) return a.focused > b.focused;
            if (a.lastFocusedMs != b.lastFocusedMs) return a.lastFocusedMs > b.lastFocusedMs;
            if (a.connectedAtMs != b.connectedAtMs) return a.connectedAtMs < b.connectedAtMs;
            return a.id < b.id;
        });
        return out;
    }

    // Dispatches a raw frameAI request JSON (`{"op":"call",...}`) to the chosen target over WS /attach.
    bool dispatchToTarget(std::string_view targetSelector,
                          const Json& frameAiPayload,
                          Json& outResult,
                          std::string& outError,
                          std::string& outChosenTargetId,
                          int timeoutMs = 45000) {
        std::shared_ptr<TargetConn> chosen;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (targets_.empty()) {
                outError = "No Frame window or browser tab is connected to ws://127.0.0.1:" +
                           std::to_string(port_) + "/attach. Open Frame.exe or https://mozg4d.github.io/frame/.";
                return false;
            }
            if (targetSelector.empty()) {
                // Pick focused or most recently focused target with deterministic tie-breakers
                for (const auto& [id, c] : targets_) {
                    if (!chosen) { chosen = c; continue; }
                    const auto& a = c->info;
                    const auto& b = chosen->info;
                    const bool better =
                        (a.focused != b.focused) ? (a.focused > b.focused) :
                        (a.lastFocusedMs != b.lastFocusedMs) ? (a.lastFocusedMs > b.lastFocusedMs) :
                        (a.connectedAtMs != b.connectedAtMs) ? (a.connectedAtMs < b.connectedAtMs) :
                        (a.id < b.id);
                    if (better) chosen = c;
                }
            } else {
                const std::string q = net::toLowerAscii(targetSelector);
                auto formatAmbiguous = [&](const std::vector<std::shared_ptr<TargetConn>>& matches) {
                    std::vector<std::string> ids;
                    ids.reserve(matches.size());
                    for (const auto& m : matches) ids.push_back(m->info.id);
                    std::sort(ids.begin(), ids.end());
                    std::string list;
                    for (std::size_t i = 0; i < ids.size(); ++i) {
                        if (i > 0) list += ", ";
                        list += ids[i];
                    }
                    outError = "Ambiguous Frame target '" + std::string(targetSelector) +
                               "' matches multiple targets: " + list +
                               ". Pass an explicit target ID from frame_targets.";
                };
                // 1. Exact ID match (unique)
                for (const auto& [id, c] : targets_) {
                    if (net::toLowerAscii(c->info.id) == q) {
                        chosen = c;
                        break;
                    }
                }
                // 2. Exact name or file match (case-insensitive)
                if (!chosen) {
                    std::vector<std::shared_ptr<TargetConn>> exactMatches;
                    for (const auto& [id, c] : targets_) {
                        if (net::toLowerAscii(c->info.name) == q || net::toLowerAscii(c->info.file) == q) {
                            exactMatches.push_back(c);
                        }
                    }
                    if (exactMatches.size() == 1u) chosen = exactMatches[0];
                    else if (exactMatches.size() > 1u) { formatAmbiguous(exactMatches); return false; }
                }
                // 3. Exact kind or substring match on name/file
                if (!chosen) {
                    std::vector<std::shared_ptr<TargetConn>> fuzzyMatches;
                    for (const auto& [id, c] : targets_) {
                        if (net::toLowerAscii(c->info.kind) == q ||
                            net::toLowerAscii(c->info.name).find(q) != std::string::npos ||
                            net::toLowerAscii(c->info.file).find(q) != std::string::npos) {
                            fuzzyMatches.push_back(c);
                        }
                    }
                    if (fuzzyMatches.size() == 1u) chosen = fuzzyMatches[0];
                    else if (fuzzyMatches.size() > 1u) { formatAmbiguous(fuzzyMatches); return false; }
                }
                if (!chosen) {
                    outError = "No connected Frame target matches '" + std::string(targetSelector) +
                               "'. Call frame_targets to list open Native/PWA targets.";
                    return false;
                }
            }
        }

        outChosenTargetId = chosen->info.id;
        const std::string reqId = "req_" + std::to_string(++reqSeq_);

        auto pending = std::make_shared<PendingCall>();
        pending->targetId = chosen->info.id;
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pending_[reqId] = pending;
        }

        Json env = Json::makeObject();
        env.set("type", Json::makeString("request"));
        env.set("id", Json::makeString(reqId));
        env.set("payload", frameAiPayload);
        const std::string msg = dumpJson(env);

        bool sent = false;
        {
            std::lock_guard<std::mutex> lk(chosen->sendMu);
            sent = (chosen->sock != INVALID_SOCKET) && net::sendWsFrame(chosen->sock, 0x1u, msg);
        }
        if (!sent) {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pending_.erase(reqId);
            outError = "Failed sending command to target '" + chosen->info.id + "' (disconnected).";
            return false;
        }

        std::unique_lock<std::mutex> ulk(pending->mu);
        const bool completed = pending->cv.wait_for(ulk, std::chrono::milliseconds(timeoutMs), [&]() {
            return pending->done;
        });

        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pending_.erase(reqId);
        }

        if (!completed) {
            outError = "Timed out waiting for Frame target '" + chosen->info.id + "' after " + std::to_string(timeoutMs) + " ms.";
            return false;
        }
        if (!pending->ok) {
            outError = pending->error.empty() ? "Frame target returned an error" : pending->error;
            return false;
        }
        outResult = std::move(pending->result);
        return true;
    }

private:
    struct TargetConn {
        SOCKET sock = INVALID_SOCKET;
        std::mutex sendMu;
        TargetInfo info;
    };

    struct PendingCall {
        std::string targetId;
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        bool ok = false;
        Json result;
        std::string error;
    };

    SOCKET listenSock_ = INVALID_SOCKET;
    std::uint16_t port_ = kDefaultHubPort;
    std::atomic<bool> running_{false};
    std::thread acceptThread_;
    McpHandler mcpHandler_;

    mutable std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<TargetConn>> targets_;
    std::atomic<std::uint64_t> targetSeq_{0};
    std::atomic<std::uint64_t> reqSeq_{0};

    std::mutex pendingMu_;
    std::unordered_map<std::string, std::shared_ptr<PendingCall>> pending_;

    void acceptLoop() {
        while (running_.load()) {
            sockaddr_in cli{};
            int len = sizeof(cli);
            SOCKET c = ::accept(listenSock_, reinterpret_cast<sockaddr*>(&cli), &len);
            if (c == INVALID_SOCKET) {
                if (!running_.load()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            std::thread([this, c]() { handleClient(c); }).detach();
        }
    }

    void handleClient(SOCKET sock) {
        net::HttpRequest req;
        if (!net::readHttpRequest(sock, req)) {
            ::closesocket(sock);
            return;
        }

        const std::string host = req.headers.count("host") ? req.headers["host"] : "";
        if (!net::isLoopbackHost(host)) {
            net::sendHttpResponse(sock, 403, "Forbidden", "application/json", "{\"error\":\"Forbidden Host\"}");
            ::closesocket(sock);
            return;
        }

        // CORS preflight for local PWA PNA check
        if (req.method == "OPTIONS") {
            net::sendHttpResponse(sock, 204, "No Content", "text/plain", "",
                                  "Access-Control-Allow-Origin: https://mozg4d.github.io\r\n"
                                  "Access-Control-Allow-Methods: GET, OPTIONS\r\n");
            ::closesocket(sock);
            return;
        }

        if (req.method == "GET" && req.path == "/health") {
            Json h = Json::makeObject();
            h.set("service", Json::makeString("frame-hub"));
            h.set("ok", Json::makeBool(true));
            h.set("port", Json::makeInt(port_));
            h.set("targets", Json::makeInt(static_cast<std::int64_t>(listTargets().size())));
            net::sendHttpResponse(sock, 200, "OK", "application/json", dumpJson(h));
            ::closesocket(sock);
            return;
        }

        // Streamable HTTP MCP endpoint (stateless session recovery, blocks browser Origin!)
        if (req.method == "POST" && req.path == "/mcp") {
            if (req.headers.count("origin") && !req.headers["origin"].empty()) {
                net::sendHttpResponse(sock, 403, "Forbidden", "application/json",
                                      "{\"error\":\"Browser Origin is not permitted on /mcp\"}");
                ::closesocket(sock);
                return;
            }
            const std::string resp = mcpHandler_ ? mcpHandler_(req.body) : std::string("{}");
            if (resp.empty()) {
                net::sendHttpResponse(sock, 202, "Accepted", "application/json", "");
            } else {
                std::string sid = req.headers.count("mcp-session-id") ? req.headers["mcp-session-id"] : "frame-hub-stateless";
                net::sendHttpResponse(sock, 200, "OK", "application/json", resp,
                                      "Mcp-Session-Id: " + sid + "\r\n");
            }
            ::closesocket(sock);
            return;
        }

        // WebSocket /attach endpoint for Native Frame.exe & Browser PWA tabs
        if (req.method == "GET" && req.path == "/attach") {
            const std::string origin = req.headers.count("origin") ? req.headers["origin"] : "";
            if (!net::isAllowedAttachOrigin(origin)) {
                net::sendHttpResponse(sock, 403, "Forbidden", "application/json",
                                      "{\"error\":\"Origin not allowed on /attach\"}");
                ::closesocket(sock);
                return;
            }
            const auto keyIt = req.headers.find("sec-websocket-key");
            if (keyIt == req.headers.end() || keyIt->second.empty()) {
                net::sendHttpResponse(sock, 400, "Bad Request", "text/plain", "Missing Sec-WebSocket-Key");
                ::closesocket(sock);
                return;
            }
            std::string acceptKey;
            if (!net::computeWsAcceptKey(keyIt->second, acceptKey)) {
                net::sendHttpResponse(sock, 500, "Internal Server Error", "text/plain", "Handshake failed");
                ::closesocket(sock);
                return;
            }

            std::string upgrade =
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: " + acceptKey + "\r\n\r\n";
            if (!net::sendAll(sock, upgrade.data(), upgrade.size())) {
                ::closesocket(sock);
                return;
            }

            serveTargetWebSocket(sock, origin);
            return;
        }

        net::sendHttpResponse(sock, 404, "Not Found", "application/json", "{\"error\":\"Not Found\"}");
        ::closesocket(sock);
    }

    void serveTargetWebSocket(SOCKET sock, const std::string& origin) {
        auto conn = std::make_shared<TargetConn>();
        conn->sock = sock;
        conn->info.id = "target_" + std::to_string(++targetSeq_);
        conn->info.kind = origin.empty() ? "native" : "pwa";
        conn->info.name = "Untitled";
        conn->info.connectedAtMs = net::nowMs();
        conn->info.lastFocusedMs = conn->info.connectedAtMs;

        {
            std::lock_guard<std::mutex> lk(mu_);
            targets_[conn->info.id] = conn;
        }

        std::uint8_t opcode = 0;
        std::string payload;
        while (running_.load() && net::recvWsMessage(sock, opcode, payload)) {
            if (opcode != 0x1u) continue; // Text frames only
            Json msg;
            if (!parseJson(payload, msg) || !msg.isObject()) continue;

            const std::string type = msg.getString("type");
            if (type == "hello" || type == "update") {
                std::lock_guard<std::mutex> lk(mu_);
                if (const auto k = msg.getString("kind"); !k.empty()) conn->info.kind = k;
                if (const auto n = msg.getString("name"); !n.empty()) conn->info.name = n;
                if (msg.findKey("file")) conn->info.file = msg.getString("file");
                if (msg.findKey("pid")) conn->info.pid = static_cast<std::int64_t>(msg.getNumber("pid", 0));
                if (msg.findKey("focused")) {
                    const bool foc = msg.getBool("focused", false);
                    conn->info.focused = foc;
                    if (foc) conn->info.lastFocusedMs = net::nowMs();
                }
            } else if (type == "response") {
                const std::string id = msg.getString("id");
                std::shared_ptr<PendingCall> p;
                {
                    std::lock_guard<std::mutex> lk(pendingMu_);
                    if (auto it = pending_.find(id); it != pending_.end()) p = it->second;
                }
                if (p) {
                    std::lock_guard<std::mutex> plk(p->mu);
                    p->ok = msg.getBool("ok", false);
                    if (const Json* r = msg.findKey("result")) p->result = *r;
                    p->error = msg.getString("error");
                    p->done = true;
                    p->cv.notify_all();
                }
            }
        }

        // Disconnect cleanup & fail any in-flight calls targeting this window
        {
            std::lock_guard<std::mutex> lk(mu_);
            targets_.erase(conn->info.id);
        }
        {
            std::vector<std::shared_ptr<PendingCall>> orphaned;
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                for (auto it = pending_.begin(); it != pending_.end();) {
                    if (it->second && it->second->targetId == conn->info.id) {
                        orphaned.push_back(it->second);
                        it = pending_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            for (const auto& p : orphaned) {
                std::lock_guard<std::mutex> plk(p->mu);
                if (!p->done) {
                    p->ok = false;
                    p->error = "Frame target '" + conn->info.id + "' disconnected while request was in flight.";
                    p->done = true;
                    p->cv.notify_all();
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(conn->sendMu);
            if (conn->sock != INVALID_SOCKET) {
                ::closesocket(conn->sock);
                conn->sock = INVALID_SOCKET;
            }
        }
    }
};

} // namespace frame::mcp
