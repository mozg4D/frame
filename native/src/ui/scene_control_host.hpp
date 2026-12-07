#pragma once

#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace frame::ui {

// =============================================================================
// On-Demand System WebView2 Scene Control Host (Option B)
// - Zero startup overhead: no COM, no thread, no WebView2 until open() or
//   ensureBackgroundRuntime() is explicitly triggered by a user click or a
//   loaded .hash containing a `frame.scene-control` descriptor with start:"ready".
// - Dedicated STA UI thread owns the standalone OS window (`Scene Control | Frame`)
//   and ICoreWebView2Controller so COM apartment mode never collides with
//   COINIT_MULTITHREADED and DOM/JS work never stalls the DX12 render loop.
// - Bridges window.frameAI / ctx.api / ctx.call / transform.setLiveBatch over
//   WebView2 postMessage directly to native CommandBus on the main thread.
// =============================================================================
class SceneControlHost {
public:
    SceneControlHost() = default;
    ~SceneControlHost();

    SceneControlHost(const SceneControlHost&) = delete;
    SceneControlHost& operator=(const SceneControlHost&) = delete;

    // Fast O(authorData) check: returns true iff scene contains any canonical
    // `frame.scene-control` opaque descriptor requesting `start: "ready"`.
    static bool hasReadySceneControlProgram(const SceneStore& scene);

    // Returns true iff scene contains any `frame.scene-control` descriptor (ready or manual).
    static bool hasAnySceneControlProgram(const SceneStore& scene);

    // Opens (or shows & focuses) the standalone `Scene Control | Frame` OS window.
    bool open(HWND ownerHwnd);

    // Lazily boots the WebView2 runtime hidden (without popping up a window) so
    // `start: "ready"` programs activate and mount their panels in the background.
    bool ensureBackgroundRuntime(HWND ownerHwnd);

    // Hides the standalone window (keeps background runtime alive if programs exist).
    void closeWindow();

    // Cleanly tears down WebView2, destroys the HWND, and joins the STA thread.
    void shutdown();

    bool isCompiledWithWebView2() const;
    bool isStarted() const { return threadStarted_.load(std::memory_order_acquire); }
    bool isRuntimeReady() const { return shellReady_.load(std::memory_order_acquire); }
    bool isWindowVisible() const { return windowVisible_.load(std::memory_order_acquire); }
    bool hasInitError() const { return initFailed_.load(std::memory_order_acquire); }
    std::string lastError() const;
    u32 mountedPanelCount() const { return panelCount_.load(std::memory_order_acquire); }

    // Synchronizes scene authorData / declarative programs / document token into WebView2.
    // Pass `documentChanged = true` on New / Open so existing panels/workers dispose cleanly.
    void syncDocument(editor::CommandBus& bus,
                      const SceneStore& scene,
                      u64 documentToken,
                      bool documentChanged);

    // Drains queued WebView2 postMessage AI requests on the main thread via executeFrameAiJson.
    // Returns true if any command mutated scene state (caller should sync GPU transforms/meshes).
    bool pump(editor::CommandBus& bus,
              SceneStore& scene,
              const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    // Executes a managed program command (`status`, `start`, `stop`, `restart`, `invoke`,
    // `job`, `terminateContext`) inside the WebView2 runtime, pumping incoming AI calls while waiting.
    bool callRuntimeCommand(const std::string& op,
                            const std::string& argsJson,
                            editor::CommandBus& bus,
                            SceneStore& scene,
                            std::string& outJson,
                            u32 timeoutMs = 8000u,
                            const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    // Cached JSON snapshot from the latest status update posted by WebView2.
    std::string cachedStatusJson() const;

    // Captures a PNG/BMP-compatible RGBA snapshot or evaluates a diagnostic script (for tests).
    bool waitUntilReady(editor::CommandBus& bus,
                        SceneStore& scene,
                        u32 timeoutMs = 10000u,
                        const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    bool evalDiagnosticJson(const std::string& jsExpr,
                            editor::CommandBus& bus,
                            SceneStore& scene,
                            std::string& outJson,
                            u32 timeoutMs = 5000u,
                            const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

private:
    bool ensureThreadStarted(HWND ownerHwnd, bool showInitially);
    void staThreadMain(HWND ownerHwnd, bool showInitially);
    void enqueueToWeb(std::string jsonUtf8);
    void enqueueShowCommand(bool show, bool focus);

    struct PendingAiRequest {
        std::string id;
        std::string kind; // "aiCall" | "aiBatch" | "listTools" | "declWidget"
        std::string tool;
        std::string payloadJson;
    };

    struct PendingRuntimeReply {
        bool        done = false;
        bool        ok   = false;
        std::string payloadJson;
    };

    std::atomic<bool> threadStarted_{false};
    std::atomic<bool> shellReady_{false};
    std::atomic<bool> windowVisible_{false};
    std::atomic<bool> initFailed_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<u32>  panelCount_{0u};
    std::atomic<u64>  nextCmdId_{1ull};

    std::thread       staThread_;
    std::atomic<HWND> hwnd_{nullptr};

    mutable std::mutex          stateMutex_;
    std::string                 lastError_;
    std::string                 cachedStatusJson_;
    std::string                 pendingSyncDocJson_;

    std::mutex                  toWebMutex_;
    std::deque<std::string>     toWebQueue_;
    std::atomic<int>            pendingShowState_{0}; // 0=none, 1=show+focus, 2=hide

    std::mutex                   fromWebMutex_;
    std::deque<PendingAiRequest> incomingAi_;

    std::mutex                                          replyMutex_;
    std::condition_variable                             replyCv_;
    std::unordered_map<std::string, PendingRuntimeReply> pendingReplies_;
};

} // namespace frame::ui
