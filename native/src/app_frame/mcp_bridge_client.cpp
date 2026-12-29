#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "app_frame/mcp_bridge_client.hpp"
#include "mcp_hub/mcp_json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace frame::app {

namespace {

constexpr std::uint16_t kDefaultHubPort = 38450;

bool sendAll(SOCKET s, const void* buf, std::size_t len) {
    const char* p = static_cast<const char*>(buf);
    std::size_t sent = 0;
    while (sent < len) {
        const int n = ::send(s, p + sent, static_cast<int>(std::min<std::size_t>(len - sent, 65536)), 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

bool recvExact(SOCKET s, void* buf, std::size_t len) {
    char* p = static_cast<char*>(buf);
    std::size_t got = 0;
    while (got < len) {
        const int n = ::recv(s, p + got, static_cast<int>(std::min<std::size_t>(len - got, 65536)), 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return true;
}

// RFC 6455 client-to-server frames MUST be masked.
bool sendWsMasked(SOCKET s, std::uint8_t opcode, std::string_view payload, std::mt19937& rng) {
    std::vector<std::uint8_t> out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<std::uint8_t>(0x80u | (opcode & 0x0Fu)));
    const std::size_t n = payload.size();
    if (n <= 125u) {
        out.push_back(static_cast<std::uint8_t>(0x80u | n));
    } else if (n <= 65535u) {
        out.push_back(static_cast<std::uint8_t>(0x80u | 126u));
        out.push_back(static_cast<std::uint8_t>((n >> 8) & 0xFFu));
        out.push_back(static_cast<std::uint8_t>(n & 0xFFu));
    } else {
        out.push_back(static_cast<std::uint8_t>(0x80u | 127u));
        const std::uint64_t len64 = static_cast<std::uint64_t>(n);
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<std::uint8_t>((len64 >> shift) & 0xFFu));
        }
    }
    const std::uint32_t m = rng();
    const std::uint8_t mask[4] = {
        static_cast<std::uint8_t>(m & 0xFFu),
        static_cast<std::uint8_t>((m >> 8) & 0xFFu),
        static_cast<std::uint8_t>((m >> 16) & 0xFFu),
        static_cast<std::uint8_t>((m >> 24) & 0xFFu),
    };
    out.insert(out.end(), mask, mask + 4);
    const std::size_t start = out.size();
    out.resize(start + n);
    for (std::size_t i = 0; i < n; ++i) {
        out[start + i] = static_cast<std::uint8_t>(static_cast<std::uint8_t>(payload[i]) ^ mask[i & 3u]);
    }
    return sendAll(s, out.data(), out.size());
}

bool recvWsUnmasked(SOCKET s, std::uint8_t& outOpcode, std::string& outPayload, std::mt19937& rng) {
    outPayload.clear();
    outOpcode = 0;
    bool started = false;

    while (true) {
        std::uint8_t h[2]{};
        if (!recvExact(s, h, 2)) return false;

        const bool fin = (h[0] & 0x80u) != 0;
        const std::uint8_t op = h[0] & 0x0Fu;
        const bool masked = (h[1] & 0x80u) != 0;
        std::uint64_t plen = h[1] & 0x7Fu;

        if (plen == 126u) {
            std::uint8_t ext[2]{};
            if (!recvExact(s, ext, 2)) return false;
            plen = (static_cast<std::uint64_t>(ext[0]) << 8) | ext[1];
        } else if (plen == 127u) {
            std::uint8_t ext[8]{};
            if (!recvExact(s, ext, 8)) return false;
            plen = 0;
            for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
        }
        if (plen > 64u * 1024u * 1024u) return false;

        std::uint8_t maskKey[4]{};
        if (masked && !recvExact(s, maskKey, 4)) return false;

        std::string chunk(static_cast<std::size_t>(plen), '\0');
        if (plen > 0 && !recvExact(s, chunk.data(), static_cast<std::size_t>(plen))) return false;
        if (masked) {
            for (std::size_t i = 0; i < chunk.size(); ++i) {
                chunk[i] = static_cast<char>(static_cast<std::uint8_t>(chunk[i]) ^ maskKey[i & 3u]);
            }
        }

        if (op == 0x8u) return false; // Close
        if (op == 0x9u) {             // Ping -> Pong
            sendWsMasked(s, 0xAu, chunk, rng);
            continue;
        }
        if (op == 0xAu) continue;     // Pong

        if (!started) {
            outOpcode = op;
            started = true;
        }
        outPayload += chunk;
        if (fin) return true;
    }
}

std::uint16_t discoverHubPort() {
    if (const char* la = std::getenv("LOCALAPPDATA"); la && *la) {
        const auto p = std::filesystem::path(la) / "Frame" / "hub.json";
        std::ifstream f(p, std::ios::binary);
        if (f.is_open()) {
            std::ostringstream ss;
            ss << f.rdbuf();
            mcp::Json j;
            if (mcp::parseJson(ss.str(), j) && j.isObject()) {
                const double portVal = j.getNumber("port", 0.0);
                if (portVal >= 1024.0 && portVal <= 65535.0) {
                    return static_cast<std::uint16_t>(portVal);
                }
            }
        }
    }
    return kDefaultHubPort;
}

} // namespace

struct McpBridgeClient::Impl {
    struct IncomingReq {
        std::string id;
        mcp::Json payload;
        u32 isolated;
    };

    bool wsaInit = false;
    std::atomic<bool> running{false};
    std::atomic<bool> hasPending{false};
    DWORD mainThreadId = 0;
    std::thread worker;

    std::mutex sockMu;
    SOCKET sock = INVALID_SOCKET;
    std::mt19937 rng{std::random_device{}()};

    std::mutex stateMu;
    std::uint64_t pid = 0;
    std::string name = "Untitled";
    std::string file;
    bool focused = true;
    std::atomic<bool> stateDirty{false};

    std::mutex queueMu;
    std::deque<IncomingReq> queue;

    void sendTextLocked(std::string_view msg) {
        if (sock != INVALID_SOCKET) {
            if (!sendWsMasked(sock, 0x1u, msg, rng)) {
                ::closesocket(sock);
                sock = INVALID_SOCKET;
            }
        }
    }

    std::string buildStateMsg(std::string_view type) {
        std::lock_guard<std::mutex> lk(stateMu);
        mcp::Json j = mcp::Json::makeObject();
        j.set("type", mcp::Json::makeString(std::string(type)));
        j.set("kind", mcp::Json::makeString("native"));
        j.set("name", mcp::Json::makeString(name));
        j.set("file", mcp::Json::makeString(file));
        j.set("pid", mcp::Json::makeInt(static_cast<std::int64_t>(pid)));
        j.set("focused", mcp::Json::makeBool(focused));
        return mcp::dumpJson(j);
    }

    void runLoop() {
        while (running.load()) {
            const std::uint16_t port = discoverHubPort();
            SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == INVALID_SOCKET) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                continue;
            }

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

            if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                ::closesocket(s);
                for (int i = 0; i < 15 && running.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }

            // RFC 6455 handshake to /attach (no Origin header -> Hub marks as native)
            std::uint8_t nonce[16]{};
            for (auto& b : nonce) b = static_cast<std::uint8_t>(rng() & 0xFFu);
            const std::string key = McpBridgeClient::base64Encode(nonce, sizeof(nonce));
            const std::string hs =
                "GET /attach HTTP/1.1\r\n"
                "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: " + key + "\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n";

            if (!sendAll(s, hs.data(), hs.size())) {
                ::closesocket(s);
                continue;
            }

            std::string resp;
            char tmp[1024];
            bool ok101 = false;
            while (resp.find("\r\n\r\n") == std::string::npos && resp.size() < 4096) {
                const int n = ::recv(s, tmp, sizeof(tmp), 0);
                if (n <= 0) break;
                resp.append(tmp, static_cast<std::size_t>(n));
            }
            if (resp.find("101 ") != std::string::npos) ok101 = true;
            if (!ok101) {
                ::closesocket(s);
                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                continue;
            }

            {
                std::lock_guard<std::mutex> lk(sockMu);
                sock = s;
                stateDirty.store(false);
                sendTextLocked(buildStateMsg("hello"));
            }

            // Receive loop
            std::uint8_t op = 0;
            std::string payload;
            while (running.load() && recvWsUnmasked(s, op, payload, rng)) {
                if (op != 0x1u) continue;
                mcp::Json msg;
                u32 isolated = 0;
                if (!mcp::parseJson(payload, msg, &isolated) || !msg.isObject()) continue;
                if (msg.getString("type") == "request") {
                    const std::string id = msg.getString("id");
                    auto* p = msg.findKeyMut("payload");
                    if (!id.empty() && p) {
                        std::lock_guard<std::mutex> qlk(queueMu);
                        queue.push_back(IncomingReq{id, std::move(*p), isolated});
                        if (!hasPending.exchange(true, std::memory_order_release)) {
                            PostThreadMessageW(mainThreadId, WM_NULL, 0, 0);
                        }
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lk(sockMu);
                if (sock != INVALID_SOCKET) {
                    ::closesocket(sock);
                    sock = INVALID_SOCKET;
                }
            }
            if (running.load()) {
                for (int i = 0; i < 10 && running.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        }
    }
};

McpBridgeClient::McpBridgeClient() : impl_(std::make_unique<Impl>()) {}

McpBridgeClient::~McpBridgeClient() {
    stop();
}

void McpBridgeClient::start(std::uint64_t pid, std::string name, std::string file, bool focused) {
    if (impl_->running.load()) return;
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        impl_->wsaInit = true;
    }
    {
        std::lock_guard<std::mutex> lk(impl_->stateMu);
        impl_->pid = pid;
        impl_->name = name.empty() ? "Untitled" : std::move(name);
        impl_->file = std::move(file);
        impl_->focused = focused;
    }
    impl_->mainThreadId = GetCurrentThreadId();
    impl_->running.store(true);
    impl_->worker = std::thread([this]() { impl_->runLoop(); });
}

void McpBridgeClient::stop() {
    if (!impl_) return;
    impl_->running.store(false);
    {
        std::lock_guard<std::mutex> lk(impl_->sockMu);
        if (impl_->sock != INVALID_SOCKET) {
            ::shutdown(impl_->sock, SD_BOTH);
            ::closesocket(impl_->sock);
            impl_->sock = INVALID_SOCKET;
        }
    }
    if (impl_->worker.joinable()) impl_->worker.join();
    if (impl_->wsaInit) {
        ::WSACleanup();
        impl_->wsaInit = false;
    }
}

void McpBridgeClient::updateState(std::string_view name, std::string_view file, bool focused) {
    if (!impl_->running.load()) return;
    bool changed = false;
    const std::string effName = name.empty() ? std::string("Untitled") : std::string(name);
    {
        std::lock_guard<std::mutex> lk(impl_->stateMu);
        if (impl_->name != effName || impl_->file != file || impl_->focused != focused) {
            impl_->name = effName;
            impl_->file = std::string(file);
            impl_->focused = focused;
            changed = true;
        }
    }
    if (changed) {
        std::lock_guard<std::mutex> lk(impl_->sockMu);
        if (impl_->sock != INVALID_SOCKET) {
            impl_->sendTextLocked(impl_->buildStateMsg("update"));
        }
    }
}

void McpBridgeClient::pollMainThread(const RequestHandler& handler) {
    if (!impl_->hasPending.load(std::memory_order_acquire)) return;

    std::deque<Impl::IncomingReq> batch;
    {
        std::lock_guard<std::mutex> qlk(impl_->queueMu);
        batch.swap(impl_->queue);
        impl_->hasPending.store(false, std::memory_order_release);
    }

    for (auto& req : batch) {
        bool ok = false;
        std::string err;
        std::string resultJson = handler(req.payload, req.isolated, ok, err);

        std::string reply;
        if (ok) {
            if (resultJson.empty()) resultJson = "null";
            reply = "{\"type\":\"response\",\"id\":" + mcp::jsonEscape(req.id) +
                    ",\"ok\":true,\"result\":" + resultJson + "}";
        } else {
            reply = "{\"type\":\"response\",\"id\":" + mcp::jsonEscape(req.id) +
                    ",\"ok\":false,\"error\":" + mcp::jsonEscape(err.empty() ? "Execution failed" : err) + "}";
        }

        std::lock_guard<std::mutex> lk(impl_->sockMu);
        impl_->sendTextLocked(reply);
    }
}

std::string McpBridgeClient::base64Encode(const std::uint8_t* data, std::size_t len) {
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

} // namespace frame::app
