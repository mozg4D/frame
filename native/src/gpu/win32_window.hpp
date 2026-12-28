#pragma once

#include "core/types.hpp"
#include "gpu/dx12_context.hpp"

#include <windows.h>

#include <array>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace frame::gpu {

struct WindowInputState {
    f32  mouseX             = 0.0f; // Physical client pixels
    f32  mouseY             = 0.0f;
    f32  mouseDeltaX        = 0.0f;
    f32  mouseDeltaY        = 0.0f;
    f32  wheelDelta         = 0.0f;
    bool leftDown           = false;
    bool rightDown          = false;
    bool middleDown         = false;
    bool leftJustPressed    = false;
    bool leftJustReleased   = false;
    bool leftClicked        = false; // True on completed non-drag release
    bool leftDoubleClicked  = false;
    bool rightJustPressed   = false;
    bool rightJustReleased  = false;
    bool rightClicked       = false;
    bool middleJustPressed  = false;
    bool middleJustReleased = false;
    bool middleClicked      = false; // True on qualifying short non-drag middle-click (Frame single/quad toggle!)
    bool altDown            = false;
    bool ctrlDown           = false;
    bool shiftDown          = false;
    f32  pressStartX        = 0.0f;
    f32  pressStartY        = 0.0f;
    bool dragged            = false;
    bool focusLost          = false; // True on WM_KILLFOCUS / unexpected WM_CAPTURECHANGED -> cancels active gestures
    bool focusGained        = false; // True on WM_SETFOCUS -> triggers immediate FileInstance / project reload check!
    bool mouseInside        = false; // True while cursor is inside client area (cleared on WM_MOUSELEAVE / WM_KILLFOCUS)
    bool touchActive        = false; // True when current left press/drag originates from direct touch (bypasses nav on gizmo)
    bool touchPanning       = false; // True during 2-finger pinch/pan gesture
    f32  touchPanDeltaX     = 0.0f;
    f32  touchPanDeltaY     = 0.0f;
    u32  keyPressed         = 0;     // Virtual key pressed this frame (0 if none)
    bool keyPressedCtrl     = false; // Modifier state snapshotted at exact WM_KEYDOWN moment
    bool keyPressedShift    = false;
    bool keyPressedAlt      = false;
    bool keyPressedMeta     = false;
    bool keyPressedBareZ    = false; // True ONLY for a fresh unmodified 'Z' press (never after releasing Ctrl/Meta while holding Z)
    u32  keyReleased        = 0;     // Virtual key released this frame (0 if none)
    std::string textInput;           // UTF-8 characters received via WM_CHAR this frame
    std::vector<std::filesystem::path> droppedFiles; // Drag-and-drop files via WM_DROPFILES
    f32  dropPosX           = 0.0f;  // Drop client X in physical pixels
    f32  dropPosY           = 0.0f;  // Drop client Y in physical pixels

    void beginFrame() {
        mouseDeltaX        = 0.0f;
        mouseDeltaY        = 0.0f;
        wheelDelta         = 0.0f;
        leftJustPressed    = false;
        leftJustReleased   = false;
        leftClicked        = false;
        leftDoubleClicked  = false;
        rightJustPressed   = false;
        rightJustReleased  = false;
        rightClicked       = false;
        middleJustPressed  = false;
        middleJustReleased = false;
        middleClicked      = false;
        focusLost          = false;
        focusGained        = false;
        touchPanDeltaX     = 0.0f;
        touchPanDeltaY     = 0.0f;
        keyPressed         = 0;
        keyPressedCtrl     = false;
        keyPressedShift    = false;
        keyPressedAlt      = false;
        keyPressedMeta     = false;
        keyPressedBareZ    = false;
        keyReleased        = 0;
        textInput.clear();
        droppedFiles.clear();
    }
};

enum class CursorKind : u8 {
    Arrow = 0,
    Hand,
    IBeam,
    SizeNS,
    SizeNESW,
    SizeAll,
    No,
    TreeChild,
    TreeLine,
};

// Native Win32 Per-Monitor DPI v2 Window with its own DXGI Flip-Model SwapChain.
// Multiple Win32Window instances share a single Dx12Context (detached Frame viewports!).
class Win32Window {
public:
    static constexpr u32 kBackBufferCount = 3;

    static void initProcessDpiAwareness();
    static bool pumpMessages();

    bool create(Dx12Context& ctx, const std::wstring& title, u32 widthDip, u32 heightDip, bool show = true, bool useStreamlineSwapChain = true);
    void destroy();

    void handleResizeIfNeeded();
    void present(bool vsync);

    HWND             hwnd() const { return hwnd_; }
    u32              width() const { return width_; }
    u32              height() const { return height_; }
    f32              dpiScale() const { return dpiScale_; }
    bool             isOpen() const { return hwnd_ != nullptr && !closed_; }
    bool             isMinimized() const { return width_ == 0 || height_ == 0; }
    bool             wasResized() const { return resizedThisFrame_; }
    void             clearResizedFlag() { resizedThisFrame_ = false; }

    u32              currentBackBufferIndex() const;
    ID3D12Resource*  currentBackBuffer() const;
    D3D12_CPU_DESCRIPTOR_HANDLE currentRtv() const;

    WindowInputState&       input() { return input_; }
    const WindowInputState& input() const { return input_; }

    void setTitle(const std::wstring& title);

    // Borderless monitor fullscreen toggle (matches HTML document.documentElement.requestFullscreen)
    bool setFullscreen(bool enabled);
    bool toggleFullscreen() { return setFullscreen(!fullscreen_); }
    bool isFullscreen() const { return fullscreen_; }
    bool isIconic() const { return hwnd_ != nullptr && IsIconic(hwnd_) != FALSE; }
    bool isVisible() const { return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE; }
    bool clientScreenOrigin(i32& outX, i32& outY) const;
    void setGeometryCallback(std::function<void()> cb) { onGeometryChanged_ = std::move(cb); }

    // Reconciles mouseInside against actual OS cursor/window-under-cursor so hover clears reliably on exit/occlusion
    void syncMouseHoverState();
    bool takeRedrawRequest(bool& hover);

    // Screen-edge pointer lock for infinite held orbit/pan/zoom/scrub (Raw Input, zero synthetic cursor warps!)
    void updateEdgePointerLock(bool gestureHeld);
    void releasePointerLock();
    bool isPointerLocked() const { return pointerLocked_; }
    static bool isQualifyingMiddleClick(f64 elapsedMs, f32 maxDistDip);

    // Native Win32 Open/Merge/Save/Export/Texture/HDRI file dialogs
    static bool showOpenHashDialog(HWND owner, std::filesystem::path& outPath);
    static bool showSaveHashDialog(HWND owner, std::filesystem::path& outPath, const std::wstring& defaultName = L"scene.hash");
    static bool showOpenSceneDialog(HWND owner, std::filesystem::path& outPath, bool merge = false);
    static bool showExportSceneDialog(HWND owner, std::filesystem::path& outPath, const std::wstring& defaultName = L"scene.glb");
    static bool showSaveWithExtDialog(HWND owner, std::filesystem::path& outPath,
                                      const wchar_t* filter, const wchar_t* defExt,
                                      const std::wstring& defaultName, const wchar_t* title = L"Save File");
    static bool copyTextToClipboard(HWND owner, const std::string& utf8);
    static bool readTextFromClipboard(HWND owner, std::string& outUtf8);
    static bool showOpenTextureDialog(HWND owner, std::filesystem::path& outPath);
    static bool showOpenHdriDialog(HWND owner, std::filesystem::path& outPath);

    void setCursor(CursorKind kind);
    CursorKind cursorKind() const { return cursorKind_; }

private:
    static HCURSOR resolveCursorHandle(CursorKind kind);
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp);

    void createBackBufferRtvs();
    void releaseBackBufferRtvs();

    Dx12Context*         ctx_  = nullptr;
    HWND                 hwnd_ = nullptr;
    ComPtr<IDXGISwapChain4> swapChain_;
    std::array<ComPtr<ID3D12Resource>, kBackBufferCount> backBuffers_{};
    std::array<u32, kBackBufferCount>                    rtvSlots_{kInvalidU32, kInvalidU32, kInvalidU32};

    u32  width_            = 0;
    u32  height_           = 0;
    u32  pendingWidth_     = 0;
    u32  pendingHeight_    = 0;
    f32  dpiScale_         = 1.0f;
    bool pendingResize_    = false;
    bool resizedThisFrame_ = false;
    bool closed_           = false;
    bool redrawRequested_  = true;
    bool hoverRequested_   = false;
    bool wasMouseInside_   = false;
    bool pointerLocked_       = false;
    bool rawMouseReg_         = false;
    bool skipFirstRawWarp_    = false;
    f32  platformMouseGain_   = 1.0f;
    bool releasingCapture_    = false;
    bool trackingMouseLeave_  = false;
    bool chorded_             = false;
    wchar_t highSurrogate_    = 0;
    bool    zHeldWithMod_     = false;
    f64     middlePressTimeMs_ = 0.0;
    f32     middleMaxDistPx_   = 0.0f;
    f32     middleLockAccumX_  = 0.0f;
    f32     middleLockAccumY_  = 0.0f;

    struct TouchContact {
        UINT32 id     = 0;
        f32    x      = 0.0f;
        f32    y      = 0.0f;
        bool   active = false;
    };
    std::array<TouchContact, 2> touchContacts_{};
    f32  prevPinchDist_       = 0.0f;
    f32  prevPinchMidX_       = 0.0f;
    f32  prevPinchMidY_       = 0.0f;

    WindowInputState input_{};
    CursorKind       cursorKind_ = CursorKind::Arrow;

    bool                  fullscreen_      = false;
    DWORD                 savedStyle_      = 0;
    DWORD                 savedExStyle_    = 0;
    WINDOWPLACEMENT       savedPlacement_{};
    std::function<void()> onGeometryChanged_;
};

} // namespace frame::gpu
