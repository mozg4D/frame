#pragma once

#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

namespace frame::ui {

struct HostViewportMetrics {
    i32  clientScreenX = 0;
    i32  clientScreenY = 0;
    f32  vpX           = 0.0f;
    f32  vpY           = 0.0f;
    f32  vpW           = 1280.0f;
    f32  vpH           = 720.0f;
    f32  dpiScale      = 1.0f;
    bool visible       = false;
    bool minimized     = false;
    bool fullscreen    = false;
};

// =============================================================================
// On-Demand System WebView2 Scene Control Host (Option B)
// - Zero startup overhead: no COM, no thread, no WebView2 until open() or
//   ensureBackgroundRuntime() is explicitly triggered by a user click or a
//   loaded .hash containing a `frame.scene-control` descriptor with start:"ready".
// - Dedicated STA UI thread owns the standalone OS window (`Scene Control | Frame`),
//   plus unlimited chromeless opaque inline overlays (owned WS_POPUP HWNDs moving
//   in lockstep with the main window) and unlimited external OS windows, all sharing
//   one ICoreWebView2Environment and JS browsing context via NewWindowRequested.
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

    // Updates main window viewport screen bounds, DPI, visibility, and fullscreen state
    // so owned overlay surfaces track window moves, resizes, and fullscreen transitions live.
    void updateViewportMetrics(const HostViewportMetrics& metrics);

    // Sets whether mode:"auto" defaults to inline overlays (EXE Player) or popup window (Editor).
    void setPlayerInlineMode(bool inlineMode);

    // Sets directories served via https://frame-assets.local/<path> for ctx.core.resourceURL(path)
    // (primary = extracted FRMP files/assets/ or scene dir, fallback = embedded FRMB assets dir).
    void setPlayerAssetsRoot(const std::filesystem::path& assetsDir,
                             const std::filesystem::path& fallbackDir = {});

    // Returns false when a mounted inline overlay has claimed defaultNavigation: false.
    bool defaultNavigationEnabled() const { return defaultNavigation_.load(std::memory_order_acquire); }

    // Registers main-thread fullscreen query/toggle callback used when JS calls ctx.control.fullscreen().
    void setFullscreenHandler(std::function<bool(std::optional<bool>)> handler);

    bool isCompiledWithWebView2() const;
    bool isStarted() const { return threadStarted_.load(std::memory_order_acquire); }
    bool isRuntimeReady() const { return shellReady_.load(std::memory_order_acquire); }
    bool isWindowVisible() const { return windowVisible_.load(std::memory_order_acquire); }
    bool hasInitError() const { return initFailed_.load(std::memory_order_acquire); }
    std::string lastError() const;
    u32 mountedPanelCount() const { return panelCount_.load(std::memory_order_acquire); }

    // Synchronizes scene authorData / declarative programs / document token into WebView2.
    // Pass `documentChanged = true` on New / Open so existing panels/workers dispose cleanly.
    void syncDocument(const SceneStore& scene,
                      u64 documentToken,
                      bool documentChanged);

    // Delivers a documented Scene Control event carrying changed object IDs and final mm poses
    // to active ctx.subscribe / ctx.lifecycle.{onHistory, onFrame} listeners in WebView2.
    void notifySceneEvent(const SceneStore& scene,
                          const std::string& type,
                          const std::string& reason,
                          const std::string& historyAction = "",
                          const std::vector<std::string>& changedHashes = {});

    // Synchronously awaits all active ctx.lifecycle.onBeforeSave hooks (pumping AI commands)
    // before HASH/export serialization writes bytes to disk.
    bool runBeforeSave(editor::CommandBus& bus,
                       SceneStore& scene,
                       const std::string& format = "hash",
                       u32 timeoutMs = 5000u,
                       const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    // Drains queued WebView2 postMessage AI requests on the main thread via executeFrameAiJson.
    // Returns true if any command mutated scene state (caller should sync GPU transforms/meshes).
    bool pump(editor::CommandBus& bus,
              SceneStore& scene,
              const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    // In pipe mode either an input line or a program request wakes the owner.
    void wakePipe() { pipeWork_.test_and_set(); pipeWork_.notify_one(); }
    void waitPipe() { pipeWork_.wait(false); pipeWork_.clear(); }

    editor::CommandResult requestCommand(std::string_view op, const editor::CommandArgs& args,
        editor::CommandBus& bus, SceneStore& scene, u32 timeoutMs,
        const std::function<void(const std::string&)>& onToolExecuted);
    editor::CommandResult requestRuntime(const std::string& op, const std::string& argsJson,
        editor::CommandBus& bus, SceneStore& scene, u32 timeoutMs,
        const std::function<void(const std::string&)>& onToolExecuted = nullptr);

    // Diagnostic adapters use the same protocol and return wire text.
    bool callRuntimeCommand(const std::string& op,
                            const std::string& argsJson,
                            editor::CommandBus& bus,
                            SceneStore& scene,
                            std::string& outJson,
                            u32 timeoutMs = 8000u,
                            const std::function<void(const std::string& toolName)>& onToolExecuted = nullptr);

    editor::CommandResult idleStatus() const;

    // Captures a PNG/BMP-compatible RGBA snapshot or evaluates a diagnostic script (for tests).
    bool waitUntilReady(u32 timeoutMs = 10000u);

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
        std::string kind; // "aiCall" | "aiBatch" | "listTools" | "declWidget" | "fullscreenReq"
        std::string tool;
        hash::FrameValue payload;
        u32 isolated = 0;
    };

    std::atomic_flag pipeWork_{};
    std::atomic<bool> threadStarted_{false};
    std::atomic<bool> shellReady_{false};
    std::atomic<u32> eventMask_{0};
    u64 eventRevision_ = 0;
    std::atomic<bool> windowVisible_{false};
    std::atomic<bool> initFailed_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<u32>  panelCount_{0u};
    std::atomic<u64>  nextCmdId_{1ull};
    std::atomic<bool> playerInlineMode_{false};
    std::atomic<bool> defaultNavigation_{true};

    std::thread       staThread_;
    std::atomic<HWND> hwnd_{nullptr};
    std::atomic<HWND> ownerHwnd_{nullptr};

    mutable std::mutex                       metricsMutex_;
    HostViewportMetrics                      viewportMetrics_{};
    bool                                     hasViewportMetrics_ = false;
    std::function<bool(std::optional<bool>)> fullscreenHandler_;
    std::filesystem::path                    playerAssetsDir_;
    std::filesystem::path                    playerFallbackAssetsDir_;

    mutable std::mutex          stateMutex_;
    std::string                 lastError_;
    std::string                 pendingSyncDocJson_;

    std::mutex                  toWebMutex_;
    std::deque<std::string>     toWebQueue_;
    std::atomic<int>            pendingShowState_{0}; // 0=none, 1=show+focus, 2=hide

    std::mutex                   fromWebMutex_;
    std::deque<PendingAiRequest> incomingAi_;

    std::mutex                                          replyMutex_;
    std::condition_variable                             replyCv_;
    std::unordered_map<std::string, std::optional<editor::CommandResult>> pendingReplies_;
};

} // namespace frame::ui
