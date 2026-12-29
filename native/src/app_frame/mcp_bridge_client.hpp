#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace frame::hash { struct FrameValue; }

namespace frame::app {

// Lightweight background RFC 6455 WebSocket client that connects Frame.exe to the
// local `frame-hub.exe` on ws://127.0.0.1:<port>/attach (default 38450 / hub.json).
// Zero WinSock/Win32 headers leaked here so main.cpp include order stays untouched.
class McpBridgeClient {
public:
    // Executes the decoded frameAI request on the main GUI/DX12 thread.
    // Returns raw JSON result text; sets outOk=false and outError on failure.
    using RequestHandler = std::function<std::string(hash::FrameValue& payload, std::uint32_t isolated, bool& outOk, std::string& outError)>;

    McpBridgeClient();
    ~McpBridgeClient();

    McpBridgeClient(const McpBridgeClient&) = delete;
    McpBridgeClient& operator=(const McpBridgeClient&) = delete;

    void start(std::uint64_t pid, std::string name, std::string file, bool focused);
    void stop();

    // Cheaply notifies the background bridge whenever the active file name or focus changes.
    void updateState(std::string_view name, std::string_view file, bool focused);

    // Lock-free fast-path when idle; dispatches any queued MCP requests on the calling (main) thread.
    void pollMainThread(const RequestHandler& handler);

    static std::string base64Encode(const std::uint8_t* data, std::size_t len);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace frame::app
