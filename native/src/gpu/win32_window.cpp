#include "gpu/win32_window.hpp"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <cmath>

namespace frame::gpu {

namespace {
constexpr wchar_t kWindowClassName[] = L"FrameNativeWindowClass";
bool gClassRegistered = false;

bool isModifierVirtualKey(u32 vk) {
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
        return true;
    default:
        return false;
    }
}

// Map physical IBM/AT Set-1 hardware scan code to canonical US-QWERTY virtual key so
// shortcuts (Ctrl+A/Z/Y/C/V/D/G/S/O/N/M/E, W/Q/S/P/L/I/H/R/T/U/K/Z/1..0/Del/etc.)
// work identically regardless of active OS keyboard layout (Russian, German, French, IME, etc.).
// Falls back to wParam when scan code is absent (e.g. synthetic PostMessage events).
u32 canonicalVirtualKey(WPARAM wp, LPARAM lp) {
    const UINT scan = (static_cast<UINT>(lp) >> 16) & 0xFFu;
    const bool ext  = (lp & (1LL << 24)) != 0;
    if (scan == 0u) return static_cast<u32>(wp);

    if (ext) {
        switch (scan) {
        case 0x1C: return VK_RETURN; // Numpad Enter
        case 0x35: return VK_DIVIDE; // Numpad /
        case 0x47: return VK_HOME;
        case 0x48: return VK_UP;
        case 0x49: return VK_PRIOR;
        case 0x4B: return VK_LEFT;
        case 0x4D: return VK_RIGHT;
        case 0x4F: return VK_END;
        case 0x50: return VK_DOWN;
        case 0x51: return VK_NEXT;
        case 0x52: return VK_INSERT;
        case 0x53: return VK_DELETE;
        default:   return static_cast<u32>(wp);
        }
    }

    switch (scan) {
    case 0x01: return VK_ESCAPE;
    case 0x02: return '1';
    case 0x03: return '2';
    case 0x04: return '3';
    case 0x05: return '4';
    case 0x06: return '5';
    case 0x07: return '6';
    case 0x08: return '7';
    case 0x09: return '8';
    case 0x0A: return '9';
    case 0x0B: return '0';
    case 0x0C: return VK_OEM_MINUS;
    case 0x0D: return VK_OEM_PLUS;
    case 0x0E: return VK_BACK;
    case 0x0F: return VK_TAB;
    case 0x10: return 'Q';
    case 0x11: return 'W';
    case 0x12: return 'E';
    case 0x13: return 'R';
    case 0x14: return 'T';
    case 0x15: return 'Y';
    case 0x16: return 'U';
    case 0x17: return 'I';
    case 0x18: return 'O';
    case 0x19: return 'P';
    case 0x1A: return VK_OEM_4;
    case 0x1B: return VK_OEM_6;
    case 0x1C: return VK_RETURN;
    case 0x1E: return 'A';
    case 0x1F: return 'S';
    case 0x20: return 'D';
    case 0x21: return 'F';
    case 0x22: return 'G';
    case 0x23: return 'H';
    case 0x24: return 'J';
    case 0x25: return 'K';
    case 0x26: return 'L';
    case 0x27: return VK_OEM_1;
    case 0x28: return VK_OEM_7;
    case 0x29: return VK_OEM_3;
    case 0x2B: return VK_OEM_5;
    case 0x2C: return 'Z';
    case 0x2D: return 'X';
    case 0x2E: return 'C';
    case 0x2F: return 'V';
    case 0x30: return 'B';
    case 0x31: return 'N';
    case 0x32: return 'M';
    case 0x33: return VK_OEM_COMMA;
    case 0x34: return VK_OEM_PERIOD;
    case 0x35: return VK_OEM_2;
    case 0x39: return VK_SPACE;
    case 0x3B: return VK_F1;
    case 0x3C: return VK_F2;
    case 0x3D: return VK_F3;
    case 0x3E: return VK_F4;
    case 0x3F: return VK_F5;
    case 0x40: return VK_F6;
    case 0x41: return VK_F7;
    case 0x42: return VK_F8;
    case 0x43: return VK_F9;
    case 0x44: return VK_F10;
    case 0x4A: return VK_SUBTRACT;
    case 0x4E: return VK_ADD;
    case 0x57: return VK_F11;
    case 0x58: return VK_F12;
    default:   return static_cast<u32>(wp);
    }
}
} // namespace

bool Win32Window::isQualifyingMiddleClick(f64 elapsedMs, f32 maxDistDip) {
    return elapsedMs >= 0.0 && elapsedMs <= 350.0 &&
           maxDistDip <= ((elapsedMs <= 180.0) ? 72.0f : 24.0f);
}

void Win32Window::initProcessDpiAwareness() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

bool Win32Window::pumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        // Present one completed gesture before a later move or a second press
        // can overwrite its hit point. A down/up pair may share this frame.
        if (msg.message == WM_LBUTTONUP || msg.message == WM_POINTERUP || msg.message == WM_RBUTTONUP) break;
    }
    return true;
}

bool Win32Window::create(Dx12Context& ctx, const std::wstring& title, u32 widthDip, u32 heightDip, bool show, bool useStreamlineSwapChain, bool paceInput) {
    ctx_ = &ctx;
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    if (!gClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc   = &Win32Window::wndProc;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        wc.hIconSm       = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWindowClassName;
        if (!RegisterClassExW(&wc)) return false;
        gClassRegistered = true;
    }

    // Estimate primary monitor DPI before window creation
    HDC screenDc = GetDC(nullptr);
    const int initDpi = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSX) : 96;
    if (screenDc) ReleaseDC(nullptr, screenDc);
    dpiScale_ = static_cast<f32>(initDpi) / 96.0f;

    const int physW = static_cast<int>(std::lround(widthDip * dpiScale_));
    const int physH = static_cast<int>(std::lround(heightDip * dpiScale_));
    RECT rc{0, 0, physW, physH};
    AdjustWindowRectExForDpi(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0, static_cast<UINT>(initDpi));

    hwnd_ = CreateWindowExW(
        0,
        kWindowClassName,
        title.c_str(),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rc.right - rc.left,
        rc.bottom - rc.top,
        nullptr,
        nullptr,
        hInst,
        this);

    if (!hwnd_) return false;

    // Dark Windows 11 title bar matching Frame PWA theme_color (#000000) & OS Drag-and-Drop support
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd_, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkMode, sizeof(darkMode));
    COLORREF captionColor = RGB(0, 0, 0);
    DwmSetWindowAttribute(hwnd_, 35 /* DWMWA_CAPTION_COLOR */, &captionColor, sizeof(captionColor));
    COLORREF captionTextColor = RGB(207, 207, 207);
    DwmSetWindowAttribute(hwnd_, 36 /* DWMWA_TEXT_COLOR */, &captionTextColor, sizeof(captionTextColor));
    DragAcceptFiles(hwnd_, TRUE);

    const UINT actualDpi = GetDpiForWindow(hwnd_);
    dpiScale_ = static_cast<f32>(actualDpi) / 96.0f;

    RECT clientRc{};
    GetClientRect(hwnd_, &clientRc);
    width_  = static_cast<u32>(std::max<LONG>(clientRc.right - clientRc.left, 1));
    height_ = static_cast<u32>(std::max<LONG>(clientRc.bottom - clientRc.top, 1));

    // Create DXGI Flip-Model SwapChain4
    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width       = width_;
    scd.Height      = height_;
    scd.Format      = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.SampleDesc  = {1, 0};
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = kBackBufferCount;
    scd.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Scaling     = DXGI_SCALING_NONE;
    scd.AlphaMode   = DXGI_ALPHA_MODE_IGNORE;
    scd.Flags       = ctx.caps().tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    if (paceInput) scd.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> sc1;
    // Match DXGI factory & D3D12 queue proxy parity: native factory MUST receive native queue (never an SL proxy queue!).
    IDXGIFactory7*      scFactory = useStreamlineSwapChain ? ctx.swapChainFactory() : ctx.factory();
    ID3D12CommandQueue* scQueue   = useStreamlineSwapChain ? ctx.directQueue()      : ctx.nativeDirectQueue();
    DX_CHECK(scFactory->CreateSwapChainForHwnd(scQueue, hwnd_, &scd, nullptr, nullptr, &sc1));
    DX_CHECK(ctx.factory()->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER));
    DX_CHECK(sc1.As(&swapChain_));
    if (paceInput) {
        frameReady_ = swapChain_->GetFrameLatencyWaitableObject();
        awaitFrame_ = true;
    }

    createBackBufferRtvs();
    pendingResize_    = false;
    resizedThisFrame_ = true;

    if (show) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
    return true;
}

void Win32Window::destroy() {
    releasePointerLock();
    if (ctx_) ctx_->waitIdle();
    releaseBackBufferRtvs();
    if (frameReady_) CloseHandle(frameReady_);
    frameReady_ = nullptr;
    awaitFrame_ = false;
    swapChain_.Reset();
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    closed_ = true;
}

void Win32Window::createBackBufferRtvs() {
    for (u32 i = 0; i < kBackBufferCount; ++i) {
        DX_CHECK(swapChain_->GetBuffer(i, IID_PPV_ARGS(&backBuffers_[i])));
        if (rtvSlots_[i] == kInvalidU32) {
            rtvSlots_[i] = ctx_->rtvHeap().allocate();
        }
        D3D12_RENDER_TARGET_VIEW_DESC rtvd{};
        rtvd.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
        rtvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        ctx_->device()->CreateRenderTargetView(backBuffers_[i].Get(), &rtvd, ctx_->rtvHeap().cpu(rtvSlots_[i]));
    }
}

void Win32Window::releaseBackBufferRtvs() {
    for (u32 i = 0; i < kBackBufferCount; ++i) {
        backBuffers_[i].Reset();
        if (ctx_ && rtvSlots_[i] != kInvalidU32) {
            ctx_->deferFreeRtvDescriptor(rtvSlots_[i]);
            rtvSlots_[i] = kInvalidU32;
        }
    }
}

void Win32Window::handleResizeIfNeeded() {
    if (!pendingResize_ || !swapChain_) return;
    pendingResize_ = false;
    if (pendingWidth_ == 0 || pendingHeight_ == 0) {
        width_ = height_ = 0;
        return;
    }
    if (pendingWidth_ == width_ && pendingHeight_ == height_) return;

    ctx_->waitIdle();
    releaseBackBufferRtvs();
    UINT flags = ctx_->caps().tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (frameReady_) flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    DX_CHECK(swapChain_->ResizeBuffers(kBackBufferCount, pendingWidth_, pendingHeight_, DXGI_FORMAT_R8G8B8A8_UNORM, flags));
    width_  = pendingWidth_;
    height_ = pendingHeight_;
    createBackBufferRtvs();
    resizedThisFrame_ = true;
}

void Win32Window::present(bool vsync) {
    if (!swapChain_ || isMinimized()) return;
    const UINT syncInterval = vsync ? 1 : 0;
    const UINT flags        = (!vsync && ctx_->caps().tearingSupported) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    const HRESULT hr = swapChain_->Present(syncInterval, flags);
    awaitFrame_ = vsync && hr == S_OK;
    if (hr != DXGI_STATUS_OCCLUDED && hr != DXGI_ERROR_WAS_STILL_DRAWING) {
        DX_CHECK(hr);
    }
}

bool Win32Window::waitForFrame(HANDLE workReady) {
    if (!frameReady_ || !awaitFrame_) return true;
    // Prefer a ready slot. While the compositor is busy the scene thread can
    // answer commands, including a second input waiting on the first reply.
    const HANDLE handles[] = {frameReady_, workReady};
    for (;;) {
        const DWORD ready = MsgWaitForMultipleObjectsEx(2, handles, INFINITE, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_OBJECT_0 + 1) return false;
        if (ready != WAIT_OBJECT_0 + 2) {
            awaitFrame_ = false;
            return true;
        }
        MSG msg{};
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

u32 Win32Window::currentBackBufferIndex() const {
    return swapChain_ ? swapChain_->GetCurrentBackBufferIndex() : 0;
}

ID3D12Resource* Win32Window::currentBackBuffer() const {
    return backBuffers_[currentBackBufferIndex()].Get();
}

D3D12_CPU_DESCRIPTOR_HANDLE Win32Window::currentRtv() const {
    return ctx_->rtvHeap().cpu(rtvSlots_[currentBackBufferIndex()]);
}

void Win32Window::setTitle(const std::wstring& title) {
    if (hwnd_) SetWindowTextW(hwnd_, title.c_str());
}

bool Win32Window::clientScreenOrigin(i32& outX, i32& outY) const {
    outX = 0;
    outY = 0;
    if (!hwnd_) return false;
    POINT pt{0, 0};
    if (!ClientToScreen(hwnd_, &pt)) return false;
    outX = static_cast<i32>(pt.x);
    outY = static_cast<i32>(pt.y);
    return true;
}

bool Win32Window::setFullscreen(bool enabled) {
    if (!hwnd_) return false;
    if (fullscreen_ == enabled) return true;
    if (enabled) {
        savedStyle_          = static_cast<DWORD>(GetWindowLongW(hwnd_, GWL_STYLE));
        savedExStyle_        = static_cast<DWORD>(GetWindowLongW(hwnd_, GWL_EXSTYLE));
        savedPlacement_.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(hwnd_, &savedPlacement_);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        if (!mon || !GetMonitorInfoW(mon, &mi)) return false;

        const DWORD fsStyle = (savedStyle_ & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)) | WS_POPUP;
        SetWindowLongW(hwnd_, GWL_STYLE, static_cast<LONG>(fsStyle));
        SetWindowLongW(hwnd_, GWL_EXSTYLE, static_cast<LONG>(savedExStyle_ & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE)));
        SetWindowPos(hwnd_, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        fullscreen_ = true;
    } else {
        SetWindowLongW(hwnd_, GWL_STYLE, static_cast<LONG>(savedStyle_ ? savedStyle_ : WS_OVERLAPPEDWINDOW));
        SetWindowLongW(hwnd_, GWL_EXSTYLE, static_cast<LONG>(savedExStyle_));
        if (savedPlacement_.length == sizeof(WINDOWPLACEMENT)) {
            SetWindowPlacement(hwnd_, &savedPlacement_);
        }
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        fullscreen_ = false;
    }
    if (onGeometryChanged_) onGeometryChanged_();
    return true;
}

void Win32Window::syncMouseHoverState() {
    if (!hwnd_ || closed_ || pointerLocked_ || input_.leftDown || input_.rightDown || input_.middleDown ||
        input_.touchActive || input_.leftJustReleased || input_.rightJustReleased || input_.middleJustReleased) {
        return;
    }
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    HWND under = WindowFromPoint(pt);
    const bool overUs = (under == hwnd_ || (under != nullptr && GetAncestor(under, GA_ROOT) == hwnd_));
    if (!overUs) {
        input_.mouseInside  = false;
        trackingMouseLeave_ = false;
        return;
    }
    ScreenToClient(hwnd_, &pt);
    const bool inClient = (pt.x >= 0 && pt.y >= 0 &&
                           pt.x < static_cast<LONG>(width_) && pt.y < static_cast<LONG>(height_));
    if (!inClient) {
        input_.mouseInside  = false;
        trackingMouseLeave_ = false;
    } else if (input_.mouseInside && !trackingMouseLeave_) {
        // Arm once after the queue drains, only on a desktop with a live OS
        // cursor over this client. Otherwise TrackMouseEvent posts a spurious
        // leave immediately, even for valid delivered mouse coordinates.
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        trackingMouseLeave_ = TrackMouseEvent(&tme) != FALSE;
    }
}

bool Win32Window::takeRedrawRequest(bool& hover) {
    const bool redraw = redrawRequested_;
    hover = hoverRequested_ || input_.mouseInside != wasMouseInside_;
    wasMouseInside_ = input_.mouseInside;
    hoverRequested_ = false;
    redrawRequested_ = false;
    return redraw;
}

void Win32Window::updateEdgePointerLock(bool gestureHeld) {
    if (!hwnd_) return;
    if (!gestureHeld) {
        releasePointerLock();
        return;
    }
    if (pointerLocked_) return;

    // Frame contract: engage screen-edge pointer lock ONLY when cursor hits a screen/virtual-desktop edge!
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    const int vx0 = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy0 = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vx1 = vx0 + GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1;
    const int vy1 = vy0 + GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1;
    constexpr int kEdgeMarginPx = 2;
    const bool atEdge = (pt.x <= vx0 + kEdgeMarginPx) || (pt.x >= vx1 - kEdgeMarginPx) ||
                        (pt.y <= vy0 + kEdgeMarginPx) || (pt.y >= vy1 - kEdgeMarginPx);
    if (!atEdge) return;

    if (!rawMouseReg_) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage     = 0x02; // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags     = 0;
        rid.hwndTarget  = hwnd_;
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) rawMouseReg_ = true;
    }
    if (!rawMouseReg_) return;

    // Query Windows Control Panel pointer speed multiplier (1..20 -> exact Windows gain curve)
    // so screen-edge raw HID deltas preserve the user's platform mouse acceleration feel!
    int winSpeed = 10;
    SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &winSpeed, 0);
    static constexpr f32 kWinSpeedTable[21] = {
        0.03125f, 0.03125f, 0.0625f, 0.125f, 0.25f, 0.375f, 0.5f, 0.625f, 0.75f, 0.875f,
        1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 2.5f, 2.75f, 3.0f, 3.25f, 3.5f
    };
    const int idx = std::clamp(winSpeed, 1, 20);
    platformMouseGain_ = kWinSpeedTable[idx] * std::max(dpiScale_, 1.0f);

    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    ClipCursor(&rc);
    ShowCursor(FALSE);
    pointerLocked_    = true;
    skipFirstRawWarp_ = true;
}

void Win32Window::releasePointerLock() {
    if (!pointerLocked_) return;
    ClipCursor(nullptr);
    ShowCursor(TRUE);
    pointerLocked_    = false;
    skipFirstRawWarp_ = false;
}

bool Win32Window::showOpenHashDialog(HWND owner, std::filesystem::path& outPath) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = L"Frame Scene (*.hash)\0*.hash\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = L"Open Frame HASH Scene";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::showSaveHashDialog(HWND owner, std::filesystem::path& outPath, const std::wstring& defaultName) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    wcsncpy_s(fileBuf, defaultName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = L"Frame Scene (*.hash)\0*.hash\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"hash";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = L"Save Frame HASH Scene";
    ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::showOpenSceneDialog(HWND owner, std::filesystem::path& outPath, bool merge) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter =
        L"All 3D & CAD Formats (*.hash;*.glb;*.gltf;*.step;*.stp;*.obj;*.stl;*.ply;*.vtk;*.3mf;*.svg;*.dxf)\0*.hash;*.glb;*.gltf;*.step;*.stp;*.obj;*.stl;*.ply;*.vtk;*.3mf;*.svg;*.dxf\0"
        L"Frame Scene (*.hash)\0*.hash\0"
        L"STEP CAD (*.step;*.stp)\0*.step;*.stp\0"
        L"glTF Binary / JSON (*.glb;*.gltf)\0*.glb;*.gltf\0"
        L"Wavefront OBJ (*.obj)\0*.obj\0"
        L"STL Mesh (*.stl)\0*.stl\0"
        L"Stanford PLY (*.ply)\0*.ply\0"
        L"3D Manufacturing Format (*.3mf)\0*.3mf\0"
        L"VTK PolyData (*.vtk)\0*.vtk\0"
        L"Vector SVG (*.svg)\0*.svg\0"
        L"AutoCAD DXF (*.dxf)\0*.dxf\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = merge ? L"Merge 3D Scene / Vector into Current Scene" : L"Open 3D Scene / Vector";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::showExportSceneDialog(HWND owner, std::filesystem::path& outPath, const std::wstring& defaultName) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    wcsncpy_s(fileBuf, defaultName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter =
        L"glTF Binary (*.glb)\0*.glb\0"
        L"Wavefront OBJ (*.obj)\0*.obj\0"
        L"Binary STL (*.stl)\0*.stl\0"
        L"Stanford PLY (*.ply)\0*.ply\0"
        L"3D Manufacturing Format (*.3mf)\0*.3mf\0"
        L"Frame HASH (*.hash)\0*.hash\0"
        L"PNG Viewport Snapshot (*.png)\0*.png\0";
    ofn.lpstrDefExt = L"glb";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = L"Export Scene / Snapshot";
    ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::showSaveWithExtDialog(HWND owner, std::filesystem::path& outPath,
                                        const wchar_t* filter, const wchar_t* defExt,
                                        const std::wstring& defaultName, const wchar_t* title) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    wcsncpy_s(fileBuf, defaultName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = defExt;
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = title;
    ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::copyTextToClipboard(HWND owner, const std::string& utf8) {
    if (utf8.empty()) return false;
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return false;
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wlen + 1) * sizeof(wchar_t));
    if (!hMem) {
        CloseClipboard();
        return false;
    }
    auto* dst = static_cast<wchar_t*>(GlobalLock(hMem));
    if (dst) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), dst, wlen);
        dst[wlen] = L'\0';
        GlobalUnlock(hMem);
    }
    const bool ok = (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr);
    if (!ok) GlobalFree(hMem);
    CloseClipboard();
    return ok;
}

bool Win32Window::readTextFromClipboard(HWND owner, std::string& outUtf8) {
    outUtf8.clear();
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(owner)) return false;
    HGLOBAL hMem = GetClipboardData(CF_UNICODETEXT);
    bool ok = false;
    if (hMem) {
        const auto* src = static_cast<const wchar_t*>(GlobalLock(hMem));
        if (src) {
            const int wlen = static_cast<int>(wcslen(src));
            if (wlen > 0) {
                const int ulen = WideCharToMultiByte(CP_UTF8, 0, src, wlen, nullptr, 0, nullptr, nullptr);
                if (ulen > 0) {
                    outUtf8.resize(static_cast<size_t>(ulen));
                    WideCharToMultiByte(CP_UTF8, 0, src, wlen, outUtf8.data(), ulen, nullptr, nullptr);
                    ok = true;
                }
            }
            GlobalUnlock(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

bool Win32Window::showOpenTextureDialog(HWND owner, std::filesystem::path& outPath) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter =
        L"Images (*.png;*.jpg;*.jpeg;*.bmp;*.webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = L"Load Material Texture Image";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

bool Win32Window::showOpenHdriDialog(HWND owner, std::filesystem::path& outPath) {
    wchar_t fileBuf[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter =
        L"Environment HDRI / Images (*.hdr;*.png;*.jpg;*.jpeg;*.webp)\0*.hdr;*.png;*.jpg;*.jpeg;*.webp\0"
        L"Radiance HDR (*.hdr)\0*.hdr\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = static_cast<DWORD>(_countof(fileBuf));
    ofn.lpstrTitle  = L"Load Environment HDRI Image";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    outPath = std::filesystem::path(fileBuf);
    return true;
}

LRESULT CALLBACK Win32Window::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Win32Window* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Win32Window*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->onMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Win32Window::onMessage(UINT msg, WPARAM wp, LPARAM lp) {
    // Sent messages can bypass PeekMessage. Latch them here, ignoring repeated
    // WM_MOUSEMOVE at a stationary cursor and unrelated queue traffic.
    if ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
        (msg > WM_MOUSEMOVE && msg <= WM_MOUSELAST) ||
        msg == WM_DROPFILES || msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
        msg == WM_CAPTURECHANGED || msg == WM_PAINT || msg == WM_DISPLAYCHANGE ||
        msg == WM_SIZE || msg == WM_DPICHANGED || msg == WM_SHOWWINDOW || msg == WM_CLOSE) {
        redrawRequested_ = true;
    }
    const auto inClient = [&](f32 x, f32 y) {
        return x >= 0.0f && y >= 0.0f && x < static_cast<f32>(width_) && y < static_cast<f32>(height_);
    };
    switch (msg) {
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
        input_.displayChanged = true;
        redrawRequested_ = true;
        return DefWindowProcW(hwnd_, msg, wp, lp);
    case WM_CLOSE:
        closed_ = true;
        return 0;

    case WM_SIZE: {
        pendingWidth_  = LOWORD(lp);
        pendingHeight_ = HIWORD(lp);
        pendingResize_ = true;
        if (onGeometryChanged_) onGeometryChanged_();
        return 0;
    }

    case WM_MOVE:
    case WM_SHOWWINDOW: {
        if (onGeometryChanged_) onGeometryChanged_();
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    case WM_WINDOWPOSCHANGED: {
        const LRESULT res = DefWindowProcW(hwnd_, msg, wp, lp);
        if (onGeometryChanged_) onGeometryChanged_();
        return res;
    }

    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wp);
        dpiScale_ = static_cast<f32>(newDpi) / 96.0f;
        const auto* suggested = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd_, nullptr,
                     suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (onGeometryChanged_) onGeometryChanged_();
        return 0;
    }

    case WM_INPUT: {
        if (pointerLocked_) {
            redrawRequested_ = true;
            UINT sz = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &sz, sizeof(RAWINPUTHEADER));
            if (sz > 0 && sz <= 256) {
                alignas(8) u8 buf[256];
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buf, &sz, sizeof(RAWINPUTHEADER)) == sz) {
                    const auto* raw = reinterpret_cast<const RAWINPUT*>(buf);
                    if (raw->header.dwType == RIM_TYPEMOUSE && (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                        f32 rx = static_cast<f32>(raw->data.mouse.lLastX);
                        f32 ry = static_cast<f32>(raw->data.mouse.lLastY);
                        // Filter one initial large centre-warp spike on lock engage while preserving genuine small motion
                        if (skipFirstRawWarp_) {
                            skipFirstRawWarp_ = false;
                            if (std::abs(rx) > 64.0f || std::abs(ry) > 64.0f) return 0;
                        }
                        // Mild platform-consistent velocity acceleration matching Windows Enhance Pointer Precision
                        const f32 mag = std::sqrt(rx * rx + ry * ry);
                        const f32 eppBoost = (mag > 4.0f) ? std::min(2.25f, 1.0f + (mag - 4.0f) * 0.045f) : 1.0f;
                        const f32 scale = platformMouseGain_ * eppBoost;
                        input_.mouseDeltaX += rx * scale;
                        input_.mouseDeltaY += ry * scale;
                        if (pointerLocked_ && input_.middleDown) {
                            middleLockAccumX_ += rx * scale;
                            middleLockAccumY_ += ry * scale;
                            middleMaxDistPx_ = std::max(
                                middleMaxDistPx_,
                                std::hypot(middleLockAccumX_, middleLockAccumY_));
                        }
                        if (raw->data.mouse.lLastX != 0 || raw->data.mouse.lLastY != 0) input_.dragged = true;
                    }
                }
            }
        }
        return 0;
    }

    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED: {
        const UINT32 pid = GET_POINTERID_WPARAM(wp);
        POINTER_INPUT_TYPE ptType = PT_POINTER;
        if (msg == WM_POINTERCAPTURECHANGED || IS_POINTER_CANCELED_WPARAM(wp)) {
            // Capture loss can arrive after the pointer has left the system.
            for (auto& contact : touchContacts_) {
                if (!contact.active || contact.id != pid) continue;
                touchContacts_[0].active = touchContacts_[1].active = false;
                input_.cancelLeft();
                input_.touchActive = input_.touchPanning = false;
                input_.focusLost = redrawRequested_ = true;
                return 0;
            }
            break;
        }
        if (!GetPointerType(pid, &ptType) || ptType != PT_TOUCH) break;
        redrawRequested_ = true;

        POINT scrPt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &scrPt);
        const f32 cx = static_cast<f32>(scrPt.x);
        const f32 cy = static_cast<f32>(scrPt.y);

        auto activeCount = [&]() -> int {
            return (touchContacts_[0].active ? 1 : 0) + (touchContacts_[1].active ? 1 : 0);
        };

        if (msg == WM_POINTERDOWN) {
            int slot = -1;
            for (int i = 0; i < 2; ++i) {
                if (touchContacts_[i].active && touchContacts_[i].id == pid) { slot = i; break; }
            }
            if (slot < 0) {
                for (int i = 0; i < 2; ++i) {
                    if (!touchContacts_[i].active) { slot = i; break; }
                }
            }
            if (slot >= 0) {
                touchContacts_[slot] = {pid, cx, cy, true};
            }
            const int cnt = activeCount();
            if (cnt == 1) {
                input_.pressLeft(cx, cy);
                input_.touchActive     = true;
                input_.touchPanning    = false;
            } else if (cnt == 2) {
                // Transition smoothly from 1-finger touch to 2-finger pinch + pan (suppress spurious leftClick)
                input_.cancelLeft();
                input_.dragged = true;
                input_.touchActive  = true;
                input_.touchPanning = true;
                prevPinchMidX_ = 0.5f * (touchContacts_[0].x + touchContacts_[1].x);
                prevPinchMidY_ = 0.5f * (touchContacts_[0].y + touchContacts_[1].y);
                const f32 dx = touchContacts_[1].x - touchContacts_[0].x;
                const f32 dy = touchContacts_[1].y - touchContacts_[0].y;
                prevPinchDist_ = std::max(std::sqrt(dx * dx + dy * dy), 1.0f);
                input_.mouseX = prevPinchMidX_;
                input_.mouseY = prevPinchMidY_;
            }
            return 0;
        } else if (msg == WM_POINTERUPDATE) {
            for (int i = 0; i < 2; ++i) {
                if (touchContacts_[i].active && touchContacts_[i].id == pid) {
                    touchContacts_[i].x = cx;
                    touchContacts_[i].y = cy;
                    break;
                }
            }
            const int cnt = activeCount();
            if (cnt == 1 && input_.leftDown) {
                input_.mouseDeltaX += (cx - input_.mouseX);
                input_.mouseDeltaY += (cy - input_.mouseY);
                input_.mouseX = cx;
                input_.mouseY = cy;
                input_.trackPressDistance(cx, cy);
            } else if (cnt == 2) {
                input_.touchPanning = true;
                const f32 midX = 0.5f * (touchContacts_[0].x + touchContacts_[1].x);
                const f32 midY = 0.5f * (touchContacts_[0].y + touchContacts_[1].y);
                const f32 dx   = touchContacts_[1].x - touchContacts_[0].x;
                const f32 dy   = touchContacts_[1].y - touchContacts_[0].y;
                const f32 dist = std::max(std::sqrt(dx * dx + dy * dy), 1.0f);
                input_.touchPanDeltaX += (midX - prevPinchMidX_);
                input_.touchPanDeltaY += (midY - prevPinchMidY_);
                if (prevPinchDist_ > 4.0f && dist > 4.0f) {
                    const f32 ratio = dist / prevPinchDist_;
                    if (std::abs(ratio - 1.0f) > 0.002f) {
                        input_.wheelDelta += std::log2(ratio) * 6.0f;
                    }
                }
                prevPinchMidX_ = midX;
                prevPinchMidY_ = midY;
                prevPinchDist_ = dist;
                input_.mouseX  = midX;
                input_.mouseY  = midY;
            }
            return 0;
        } else {
            for (int i = 0; i < 2; ++i) {
                if (touchContacts_[i].active && touchContacts_[i].id == pid) {
                    touchContacts_[i].active = false;
                    break;
                }
            }
            const int cnt = activeCount();
            if (cnt < 2) input_.touchPanning = false;
            if (cnt == 0) {
                input_.releaseLeft(cx, cy, inClient(cx, cy), false);
                input_.touchActive = false;
            }
            return 0;
        }
    }

    case WM_MOUSEMOVE: {
        const f32 nx = static_cast<f32>(GET_X_LPARAM(lp));
        const f32 ny = static_cast<f32>(GET_Y_LPARAM(lp));
        if (nx != input_.mouseX || ny != input_.mouseY) {
            if (pointerLocked_ || input_.leftDown || input_.rightDown || input_.middleDown || input_.touchActive)
                redrawRequested_ = true;
            else
                hoverRequested_ = true;
        }
        input_.mouseInside = inClient(nx, ny);
        if (!input_.mouseInside) trackingMouseLeave_ = false;
        if (!pointerLocked_) {
            input_.mouseDeltaX += (nx - input_.mouseX);
            input_.mouseDeltaY += (ny - input_.mouseY);
        }
        input_.mouseX = nx;
        input_.mouseY = ny;
        if (input_.leftDown || input_.rightDown || input_.middleDown) {
            input_.trackPressDistance(nx, ny);
            if (input_.middleDown && !pointerLocked_) {
                middleMaxDistPx_ = std::max(middleMaxDistPx_, std::hypot(nx - input_.pressStartX, ny - input_.pressStartY));
            }
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouseLeave_ = false;
        input_.mouseInside  = false;
        return 0;

    case WM_NCMOUSEMOVE:
        trackingMouseLeave_ = false;
        input_.mouseInside  = false;
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const bool otherHeld = input_.rightDown || input_.middleDown;
        SetCapture(hwnd_);
        input_.pressLeft(static_cast<f32>(GET_X_LPARAM(lp)), static_cast<f32>(GET_Y_LPARAM(lp)), msg == WM_LBUTTONDBLCLK);
        if (!otherHeld) chorded_ = false;
        if (input_.leftDown && input_.rightDown) {
            chorded_       = true;
            input_.dragged = true;
        }
        input_.altDown         = (GetKeyState(VK_MENU) & 0x8000) != 0;
        input_.ctrlDown        = (wp & MK_CONTROL) != 0;
        input_.shiftDown       = (wp & MK_SHIFT) != 0;
        return 0;
    }

    case WM_LBUTTONUP: {
        if (!input_.leftDown) return 0;
        const f32 x = static_cast<f32>(GET_X_LPARAM(lp)), y = static_cast<f32>(GET_Y_LPARAM(lp));
        input_.releaseLeft(x, y, inClient(x, y), chorded_);
        if (!input_.mouseInside) trackingMouseLeave_ = false;
        const bool anyStillDown = input_.rightDown || input_.middleDown;
        if (!anyStillDown) {
            releasingCapture_ = true;
            ReleaseCapture();
            releasingCapture_ = false;
            releasePointerLock();
        }
        input_.altDown          = (GetKeyState(VK_MENU) & 0x8000) != 0;
        input_.ctrlDown         = (wp & MK_CONTROL) != 0;
        input_.shiftDown        = (wp & MK_SHIFT) != 0;
        if (!anyStillDown) chorded_ = false;
        return 0;
    }

    case WM_RBUTTONDOWN: {
        const bool otherHeld = input_.leftDown || input_.middleDown;
        SetCapture(hwnd_);
        input_.mouseInside      = true;
        input_.rightDown        = true;
        input_.rightJustPressed = true;
        if (!otherHeld) {
            input_.dragged     = false;
            chorded_           = false;
            input_.mouseDeltaX = 0.0f;
            input_.mouseDeltaY = 0.0f;
        }
        if (input_.leftDown && input_.rightDown) {
            chorded_       = true;
            input_.dragged = true;
        }
        input_.altDown          = (GetKeyState(VK_MENU) & 0x8000) != 0;
        input_.ctrlDown         = (wp & MK_CONTROL) != 0;
        input_.shiftDown        = (wp & MK_SHIFT) != 0;
        input_.pressStartX      = static_cast<f32>(GET_X_LPARAM(lp));
        input_.pressStartY      = static_cast<f32>(GET_Y_LPARAM(lp));
        input_.mouseX           = input_.pressStartX;
        input_.mouseY           = input_.pressStartY;
        return 0;
    }

    case WM_RBUTTONUP: {
        const bool wasRightDown = input_.rightDown;
        input_.rightDown = false;
        const bool anyStillDown = input_.leftDown || input_.middleDown;
        if (!anyStillDown) {
            releasingCapture_ = true;
            ReleaseCapture();
            releasingCapture_ = false;
            releasePointerLock();
        }
        const f32 rx = static_cast<f32>(GET_X_LPARAM(lp));
        const f32 ry = static_cast<f32>(GET_Y_LPARAM(lp));
        input_.mouseX = rx;
        input_.mouseY = ry;
        input_.mouseInside = inClient(rx, ry);
        if (!input_.mouseInside) trackingMouseLeave_ = false;
        if (wasRightDown) input_.trackPressDistance(rx, ry);
        input_.rightJustReleased = wasRightDown;
        if (wasRightDown && input_.mouseInside && !input_.dragged && !chorded_) input_.rightClicked = true;
        if (!anyStillDown) chorded_ = false;
        return 0;
    }

    case WM_MBUTTONDOWN: {
        const bool otherHeld = input_.leftDown || input_.rightDown;
        SetCapture(hwnd_);
        input_.mouseInside       = true;
        input_.middleDown        = true;
        input_.middleJustPressed = true;
        if (!otherHeld) {
            input_.dragged     = false;
            chorded_           = false;
            input_.mouseDeltaX = 0.0f;
            input_.mouseDeltaY = 0.0f;
        }
        input_.altDown           = (GetKeyState(VK_MENU) & 0x8000) != 0;
        input_.ctrlDown          = (wp & MK_CONTROL) != 0;
        input_.shiftDown         = (wp & MK_SHIFT) != 0;
        input_.pressStartX       = static_cast<f32>(GET_X_LPARAM(lp));
        input_.pressStartY       = static_cast<f32>(GET_Y_LPARAM(lp));
        input_.mouseX            = input_.pressStartX;
        input_.mouseY            = input_.pressStartY;
        middlePressTimeMs_       = Clock::nowMs();
        middleMaxDistPx_         = 0.0f;
        middleLockAccumX_        = 0.0f;
        middleLockAccumY_        = 0.0f;
        return 0;
    }

    case WM_MBUTTONUP: {
        const bool wasMiddleDown = input_.middleDown;
        input_.middleDown = false;
        const bool anyStillDown = input_.leftDown || input_.rightDown;
        if (!anyStillDown) {
            releasingCapture_ = true;
            ReleaseCapture();
            releasingCapture_ = false;
            releasePointerLock();
        }
        const f32 rx = static_cast<f32>(GET_X_LPARAM(lp));
        const f32 ry = static_cast<f32>(GET_Y_LPARAM(lp));
        input_.mouseX = rx;
        input_.mouseY = ry;
        input_.mouseInside = inClient(rx, ry);
        if (!input_.mouseInside) trackingMouseLeave_ = false;
        input_.middleJustReleased = true;
        const f64 elapsedMs = Clock::nowMs() - middlePressTimeMs_;
        const f32 finalDistPx = std::max(
            middleMaxDistPx_,
            std::hypot(rx - input_.pressStartX, ry - input_.pressStartY));
        const f32 maxDistDip = finalDistPx / std::max(dpiScale_, 1.0f);
        if (wasMiddleDown && !chorded_ && isQualifyingMiddleClick(elapsedMs, maxDistDip)) {
            input_.middleClicked = true;
        }
        if (!anyStillDown) chorded_ = false;
        return 0;
    }

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        POINT dropPt{};
        if (DragQueryPoint(hDrop, &dropPt)) {
            input_.dropPosX = static_cast<f32>(dropPt.x);
            input_.dropPosY = static_cast<f32>(dropPt.y);
            input_.mouseX   = input_.dropPosX;
            input_.mouseY   = input_.dropPosY;
        }
        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len > 0) {
                std::wstring pathW(len, L'\0');
                DragQueryFileW(hDrop, i, pathW.data(), len + 1);
                input_.droppedFiles.emplace_back(std::move(pathW));
            }
        }
        DragFinish(hDrop);
        return 0;
    }

    case WM_MOUSEWHEEL:
        input_.wheelDelta += static_cast<f32>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<f32>(WHEEL_DELTA);
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const bool altNow   = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool ctrlNow  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shiftNow = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool metaNow  = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
        input_.altDown   = altNow;
        input_.ctrlDown  = ctrlNow;
        input_.shiftDown = shiftNow;
        const u32 vk = canonicalVirtualKey(wp, lp);
        if (vk == VK_ESCAPE && pointerLocked_) {
            releasePointerLock();
        }
        const bool isRepeat = (lp & (1LL << 30)) != 0;
        if (vk == 'Z') {
            if (!isRepeat) {
                zHeldWithMod_ = ctrlNow || metaNow || altNow;
            } else if (ctrlNow || metaNow || altNow) {
                zHeldWithMod_ = true;
            }
        }
        if (!isModifierVirtualKey(vk) &&
            (!isRepeat || vk == VK_BACK || vk == VK_DELETE || vk == VK_LEFT || vk == VK_RIGHT)) {
            input_.keyPressed      = vk;
            input_.keyPressedCtrl  = ctrlNow;
            input_.keyPressedShift = shiftNow;
            input_.keyPressedAlt   = altNow;
            input_.keyPressedMeta  = metaNow;
            input_.keyPressedBareZ = (vk == 'Z' && !isRepeat && !zHeldWithMod_ && !ctrlNow && !metaNow && !altNow && !shiftNow);
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_MENU) return 0; // Don't steal focus to system menu on Alt-orbit!
        break;
    }

    case WM_CHAR: {
        const wchar_t wc = static_cast<wchar_t>(wp);
        if (wc >= 0xD800 && wc <= 0xDBFF) {
            highSurrogate_ = wc;
            return 0;
        }
        if (wc >= 0xDC00 && wc <= 0xDFFF) {
            if (highSurrogate_ != 0) {
                const wchar_t pair[2] = {highSurrogate_, wc};
                highSurrogate_ = 0;
                char utf8[8]{};
                const int n = WideCharToMultiByte(CP_UTF8, 0, pair, 2, utf8, sizeof(utf8), nullptr, nullptr);
                if (n > 0) input_.textInput.append(utf8, static_cast<size_t>(n));
            }
            return 0;
        }
        highSurrogate_ = 0;
        if (wc >= 32 && wc != 127) {
            char utf8[8]{};
            const int n = WideCharToMultiByte(CP_UTF8, 0, &wc, 1, utf8, sizeof(utf8), nullptr, nullptr);
            if (n > 0) input_.textInput.append(utf8, static_cast<size_t>(n));
        }
        return 0;
    }

    case WM_KEYUP:
    case WM_SYSKEYUP: {
        input_.altDown   = (GetKeyState(VK_MENU) & 0x8000) != 0;
        input_.ctrlDown  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        input_.shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const u32 vk = canonicalVirtualKey(wp, lp);
        if (vk == 'Z') zHeldWithMod_ = false;
        if (!isModifierVirtualKey(vk)) {
            input_.keyReleased = vk;
        }
        break;
    }

    case WM_SETFOCUS:
        input_.focusGained = true;
        break;

    case WM_CANCELMODE:
    case WM_KILLFOCUS:
        redrawRequested_ = true;
        releasePointerLock();
        trackingMouseLeave_ = false;
        zHeldWithMod_       = false;
        chorded_            = false;
        input_.mouseInside  = false;
        input_.cancelLeft();
        input_.rightDown = input_.middleDown = false;
        input_.altDown = input_.ctrlDown = input_.shiftDown = false;
        input_.touchActive = input_.touchPanning = false;
        touchContacts_[0].active = touchContacts_[1].active = false;
        input_.focusLost = true;
        break;

    case WM_CAPTURECHANGED:
        if (!releasingCapture_ && reinterpret_cast<HWND>(lp) != hwnd_) {
            releasePointerLock();
            chorded_ = false;
            if (input_.leftDown || input_.rightDown || input_.middleDown) {
                input_.cancelLeft();
                input_.rightDown = input_.middleDown = false;
                input_.focusLost = true;
            }
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(resolveCursorHandle(cursorKind_));
            return TRUE;
        }
        break;

    default:
        break;
    }

    return DefWindowProcW(hwnd_, msg, wp, lp);
}

namespace {

HCURSOR createStrokeArrowCursor(bool verticalDown) {
    constexpr int kSz = 24;
    struct Seg { f32 x0, y0, x1, y1; };
    const auto segs = verticalDown
        ? std::array<Seg, 3>{{{6.0f, 3.0f, 6.0f, 16.0f}, {3.0f, 12.0f, 6.0f, 20.0f}, {6.0f, 20.0f, 9.0f, 12.0f}}}
        : std::array<Seg, 3>{{{3.0f, 6.0f, 16.0f, 6.0f}, {12.0f, 3.0f, 20.0f, 6.0f}, {20.0f, 6.0f, 12.0f, 9.0f}}};

    auto distSeg = [](f32 px, f32 py, const Seg& s) -> f32 {
        const f32 dx = s.x1 - s.x0, dy = s.y1 - s.y0;
        const f32 l2 = dx * dx + dy * dy;
        const f32 t = (l2 > 1e-6f) ? std::clamp(((px - s.x0) * dx + (py - s.y0) * dy) / l2, 0.0f, 1.0f) : 0.0f;
        return std::hypot(px - (s.x0 + t * dx), py - (s.y0 + t * dy));
    };

    BITMAPV5HEADER bi{};
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = kSz;
    bi.bV5Height      = -kSz;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000u;
    bi.bV5GreenMask   = 0x0000FF00u;
    bi.bV5BlueMask    = 0x000000FFu;
    bi.bV5AlphaMask   = 0xFF000000u;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hdc) ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return LoadCursorW(nullptr, IDC_ARROW);
    }
    auto* px = static_cast<u32*>(bits);
    for (int y = 0; y < kSz; ++y) {
        for (int x = 0; x < kSz; ++x) {
            const f32 fx = static_cast<f32>(x) + 0.5f;
            const f32 fy = static_cast<f32>(y) + 0.5f;
            f32 d = 1e9f;
            for (const auto& s : segs) d = std::min(d, distSeg(fx, fy, s));
            // Outer black stroke radius 2.5px, inner white stroke radius 1.2px
            const f32 outerA = std::clamp(2.5f + 0.5f - d, 0.0f, 1.0f);
            const f32 innerA = std::clamp(1.2f + 0.5f - d, 0.0f, 1.0f);
            const u32 a = static_cast<u32>(std::lround(outerA * 255.0f));
            const u32 v = static_cast<u32>(std::lround(innerA * 255.0f));
            px[y * kSz + x] = (a << 24) | (v << 16) | (v << 8) | v;
        }
    }
    HBITMAP hMask = CreateBitmap(kSz, kSz, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon    = FALSE;
    ii.xHotspot = verticalDown ? 6u : 3u;
    ii.yHotspot = verticalDown ? 3u : 6u;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HCURSOR cur = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    if (hMask) DeleteObject(hMask);
    return cur ? cur : LoadCursorW(nullptr, IDC_ARROW);
}

} // namespace

HCURSOR Win32Window::resolveCursorHandle(CursorKind kind) {
    static HCURSOR sTreeChild = nullptr;
    static HCURSOR sTreeLine  = nullptr;
    switch (kind) {
    case CursorKind::Hand:     return LoadCursorW(nullptr, IDC_HAND);
    case CursorKind::IBeam:    return LoadCursorW(nullptr, IDC_IBEAM);
    case CursorKind::SizeNS:   return LoadCursorW(nullptr, IDC_SIZENS);
    case CursorKind::SizeNESW: return LoadCursorW(nullptr, IDC_SIZENESW);
    case CursorKind::SizeAll:  return LoadCursorW(nullptr, IDC_SIZEALL);
    case CursorKind::No:       return LoadCursorW(nullptr, IDC_NO);
    case CursorKind::TreeChild:
        if (!sTreeChild) sTreeChild = createStrokeArrowCursor(true);
        return sTreeChild;
    case CursorKind::TreeLine:
        if (!sTreeLine) sTreeLine = createStrokeArrowCursor(false);
        return sTreeLine;
    case CursorKind::Arrow:
    default:
        return LoadCursorW(nullptr, IDC_ARROW);
    }
}

void Win32Window::setCursor(CursorKind kind) {
    if (cursorKind_ == kind) return;
    cursorKind_ = kind;
    if (hwnd_ && (input_.mouseInside || GetCapture() == hwnd_)) {
        SetCursor(resolveCursorHandle(kind));
    }
}

} // namespace frame::gpu
