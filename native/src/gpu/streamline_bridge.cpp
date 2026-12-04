#include "gpu/streamline_bridge.hpp"
#include "gpu/dx12_context.hpp"

#pragma warning(push, 0)
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_d.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>
#pragma warning(pop)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace frame::gpu {

namespace {

void slLogCallback(sl::LogType type, const char* msg) {
    if (!msg) return;
    if (type == sl::LogType::eError) {
        std::fprintf(stderr, "[Streamline ERR] %s", msg);
    } else if (type == sl::LogType::eWarn) {
        std::fprintf(stderr, "[Streamline WARN] %s", msg);
    }
}

sl::DLSSMode toSlDlssMode(DlssQuality q) {
    switch (q) {
    case DlssQuality::DLAA:        return sl::DLSSMode::eDLAA;
    case DlssQuality::Quality:     return sl::DLSSMode::eMaxQuality;
    case DlssQuality::Balanced:    return sl::DLSSMode::eBalanced;
    case DlssQuality::Performance: return sl::DLSSMode::eMaxPerformance;
    default:                       return sl::DLSSMode::eOff;
    }
}

// Column-major Mat4f (M * v_col) has identical 16-float memory layout to row-major sl::float4x4 (v_row * M^T)!
sl::float4x4 toSlMat4(const Mat4f& m) {
    sl::float4x4 out{};
    std::memcpy(&out.row[0].x, m.m, sizeof(f32) * 16);
    return out;
}

void restoreBindlessCommandListState(Dx12Context& ctx, ID3D12GraphicsCommandList7* cmd) {
    ID3D12DescriptorHeap* heaps[] = {ctx.bindlessHeap().heap()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetComputeRootSignature(ctx.globalRootSignature());
    cmd->SetGraphicsRootSignature(ctx.globalRootSignature());
}

} // namespace

struct StreamlineBridge::Impl {
    HMODULE module = nullptr;

    // Dynamically resolved Streamline core APIs (keeps native d3d12.lib / dxgi.lib linking intact!)
    PFun_slInit*                 slInit                 = nullptr;
    PFun_slShutdown*             slShutdown             = nullptr;
    PFun_slIsFeatureSupported*   slIsFeatureSupported   = nullptr;
    PFun_slGetFeatureVersion*    slGetFeatureVersion    = nullptr;
    PFun_slSetD3DDevice*         slSetD3DDevice         = nullptr;
    PFun_slGetNewFrameToken*     slGetNewFrameToken     = nullptr;
    PFun_slSetConstants*         slSetConstants         = nullptr;
    PFun_slSetTagForFrame*       slSetTagForFrame       = nullptr;
    PFun_slEvaluateFeature*      slEvaluateFeature      = nullptr;
    PFun_slAllocateResources*    slAllocateResources    = nullptr;
    PFun_slFreeResources*        slFreeResources        = nullptr;
    PFun_slGetFeatureFunction*   slGetFeatureFunction   = nullptr;
    PFun_slUpgradeInterface*     slUpgradeInterface     = nullptr;
    PFun_slGetNativeInterface*   slGetNativeInterface   = nullptr;

    // Dynamically resolved feature APIs (queried after slSetD3DDevice)
    PFun_slDLSSDGetOptimalSettings* slDLSSDGetOptimalSettings = nullptr;
    PFun_slDLSSDSetOptions*         slDLSSDSetOptions         = nullptr;
    PFun_slDLSSDGetState*           slDLSSDGetState           = nullptr;

    PFun_slDLSSGetOptimalSettings*  slDLSSGetOptimalSettings  = nullptr;
    PFun_slDLSSSetOptions*          slDLSSSetOptions          = nullptr;
    PFun_slDLSSGetState*            slDLSSGetState            = nullptr;

    PFun_slReflexSetOptions*        slReflexSetOptions        = nullptr;
    PFun_slReflexGetState*          slReflexGetState          = nullptr;
    PFun_slReflexSleep*             slReflexSleep             = nullptr;
    PFun_slPCLSetMarker*            slPCLSetMarker            = nullptr;
    PFun_slPCLSetOptions*           slPCLSetOptions           = nullptr;

    PFun_slDLSSGSetOptions*         slDLSSGSetOptions         = nullptr;
    PFun_slDLSSGGetState*           slDLSSGGetState           = nullptr;

    sl::FrameToken* currentFrame = nullptr;
};

StreamlineBridge::~StreamlineBridge() {
    shutdown();
}

bool StreamlineBridge::initEarly(const std::filesystem::path& pluginDir, bool enableVerboseLog) {
    if (caps_.initialized) return true;

    const std::filesystem::path interposerPath = pluginDir / L"sl.interposer.dll";
    if (!std::filesystem::exists(interposerPath)) {
        caps_.statusSummary = "Streamline DLLs not found (CPU/GPU fallback)";
        return false;
    }

    const std::wstring absPath = std::filesystem::absolute(interposerPath).wstring();
    if (!sl::security::verifyEmbeddedSignature(absPath.c_str())) {
        std::fprintf(stderr, "[Streamline] Signature check failed for %S — disabling Streamline.\n", absPath.c_str());
        caps_.statusSummary = "Streamline signature check failed";
        return false;
    }

    HMODULE mod = LoadLibraryW(absPath.c_str());
    if (!mod) {
        caps_.statusSummary = "Failed to load sl.interposer.dll";
        return false;
    }

    impl_ = new Impl{};
    impl_->module = mod;

    auto resolve = [&](auto& dst, const char* sym) -> bool {
        dst = reinterpret_cast<std::remove_reference_t<decltype(dst)>>(GetProcAddress(mod, sym));
        return dst != nullptr;
    };

    const bool coreOk =
        resolve(impl_->slInit,               "slInit") &&
        resolve(impl_->slShutdown,           "slShutdown") &&
        resolve(impl_->slIsFeatureSupported, "slIsFeatureSupported") &&
        resolve(impl_->slGetFeatureVersion,  "slGetFeatureVersion") &&
        resolve(impl_->slSetD3DDevice,       "slSetD3DDevice") &&
        resolve(impl_->slGetNewFrameToken,   "slGetNewFrameToken") &&
        resolve(impl_->slSetConstants,       "slSetConstants") &&
        resolve(impl_->slSetTagForFrame,     "slSetTagForFrame") &&
        resolve(impl_->slEvaluateFeature,    "slEvaluateFeature") &&
        resolve(impl_->slAllocateResources,  "slAllocateResources") &&
        resolve(impl_->slFreeResources,      "slFreeResources") &&
        resolve(impl_->slGetFeatureFunction, "slGetFeatureFunction") &&
        resolve(impl_->slUpgradeInterface,   "slUpgradeInterface") &&
        resolve(impl_->slGetNativeInterface, "slGetNativeInterface");

    if (!coreOk) {
        FreeLibrary(mod);
        delete impl_;
        impl_ = nullptr;
        caps_.statusSummary = "Incomplete sl.interposer.dll exports";
        return false;
    }
    caps_.loaded = true;

    const std::wstring absPluginDir = std::filesystem::absolute(pluginDir).wstring();
    const wchar_t* pluginPaths[] = {absPluginDir.c_str()};

    const sl::Feature features[] = {
        sl::kFeatureDLSS,
        sl::kFeatureDLSS_RR,
        sl::kFeatureReflex,
        sl::kFeaturePCL,
        sl::kFeatureDLSS_G,
    };

    sl::Preferences pref{};
    pref.showConsole        = false;
    pref.logLevel           = enableVerboseLog ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.pathsToPlugins     = pluginPaths;
    pref.numPathsToPlugins  = 1;
    pref.pathToLogsAndData  = nullptr;
    pref.logMessageCallback = &slLogCallback;
    pref.flags              = sl::PreferenceFlags::eDisableCLStateTracking |
                              sl::PreferenceFlags::eUseManualHooking |
                              sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad     = features;
    pref.numFeaturesToLoad  = static_cast<uint32_t>(_countof(features));
    pref.engine             = sl::EngineType::eCustom;
    pref.engineVersion      = "0.1.0";
    pref.projectId          = "7b6f2b31-8b4d-4d6f-9c2a-3f4e5a1b2c3d";
    pref.renderAPI          = sl::RenderAPI::eD3D12;

    const sl::Result initRes = impl_->slInit(pref, sl::kSDKVersion);
    if (initRes != sl::Result::eOk) {
        std::fprintf(stderr, "[Streamline] slInit failed (code=%d) — continuing with fallback.\n", static_cast<int>(initRes));
        FreeLibrary(mod);
        delete impl_;
        impl_ = nullptr;
        caps_.loaded = false;
        caps_.statusSummary = "slInit failed";
        return false;
    }

    caps_.initialized = true;
    return true;
}

bool StreamlineBridge::attachDevice(IDXGIAdapter4* adapter, ID3D12Device10* nativeDevice) {
    if (!impl_ || !caps_.initialized || !adapter || !nativeDevice) return false;

    DXGI_ADAPTER_DESC3 adesc{};
    if (FAILED(adapter->GetDesc3(&adesc))) return false;

    sl::AdapterInfo adapterInfo{};
    adapterInfo.deviceLUID            = reinterpret_cast<uint8_t*>(&adesc.AdapterLuid);
    adapterInfo.deviceLUIDSizeInBytes = sizeof(LUID);

    const sl::Result devRes = impl_->slSetD3DDevice(nativeDevice);
    if (devRes != sl::Result::eOk) {
        std::fprintf(stderr, "[Streamline] slSetD3DDevice failed (code=%d).\n", static_cast<int>(devRes));
        return false;
    }
    deviceAttached_ = true;

    caps_.dlssSupported   = (impl_->slIsFeatureSupported(sl::kFeatureDLSS, adapterInfo) == sl::Result::eOk);
    caps_.dlssRRSupported = (impl_->slIsFeatureSupported(sl::kFeatureDLSS_RR, adapterInfo) == sl::Result::eOk);
    caps_.reflexSupported = (impl_->slIsFeatureSupported(sl::kFeatureReflex, adapterInfo) == sl::Result::eOk);
    caps_.pclSupported    = (impl_->slIsFeatureSupported(sl::kFeaturePCL, adapterInfo) == sl::Result::eOk);
    caps_.dlssGSupported  = (impl_->slIsFeatureSupported(sl::kFeatureDLSS_G, adapterInfo) == sl::Result::eOk);

    auto importFeat = [&](sl::Feature f, const char* fnName, auto& outPtr) -> bool {
        void* raw = nullptr;
        if (impl_->slGetFeatureFunction(f, fnName, raw) == sl::Result::eOk && raw) {
            outPtr = reinterpret_cast<std::remove_reference_t<decltype(outPtr)>>(raw);
            return true;
        }
        return false;
    };

    if (caps_.dlssRRSupported) {
        const bool ok = importFeat(sl::kFeatureDLSS_RR, "slDLSSDGetOptimalSettings", impl_->slDLSSDGetOptimalSettings) &&
                        importFeat(sl::kFeatureDLSS_RR, "slDLSSDSetOptions",         impl_->slDLSSDSetOptions) &&
                        importFeat(sl::kFeatureDLSS_RR, "slDLSSDGetState",           impl_->slDLSSDGetState);
        if (!ok) caps_.dlssRRSupported = false;
    }
    if (caps_.dlssSupported) {
        const bool ok = importFeat(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", impl_->slDLSSGetOptimalSettings) &&
                        importFeat(sl::kFeatureDLSS, "slDLSSSetOptions",         impl_->slDLSSSetOptions) &&
                        importFeat(sl::kFeatureDLSS, "slDLSSGetState",           impl_->slDLSSGetState);
        if (!ok) caps_.dlssSupported = false;
    }
    if (caps_.reflexSupported) {
        const bool ok = importFeat(sl::kFeatureReflex, "slReflexSetOptions", impl_->slReflexSetOptions) &&
                        importFeat(sl::kFeatureReflex, "slReflexGetState",   impl_->slReflexGetState) &&
                        importFeat(sl::kFeatureReflex, "slReflexSleep",      impl_->slReflexSleep);
        if (!ok) {
            caps_.reflexSupported = false;
        } else {
            sl::ReflexState st{};
            if (impl_->slReflexGetState(st) == sl::Result::eOk) {
                caps_.reflexLowLatencyOk = st.lowLatencyAvailable;
            }
            setReflexMode(reflexMode_);
        }
    }
    if (caps_.pclSupported) {
        const bool ok = importFeat(sl::kFeaturePCL, "slPCLSetMarker",  impl_->slPCLSetMarker) &&
                        importFeat(sl::kFeaturePCL, "slPCLSetOptions", impl_->slPCLSetOptions);
        if (!ok) {
            caps_.pclSupported = false;
        } else {
            sl::PCLOptions pclOpt{};
            pclOpt.virtualKey = sl::PCLHotKey::eUsePingMessage;
            impl_->slPCLSetOptions(pclOpt);
        }
    }
    if (caps_.dlssGSupported) {
        const bool ok = importFeat(sl::kFeatureDLSS_G, "slDLSSGSetOptions", impl_->slDLSSGSetOptions) &&
                        importFeat(sl::kFeatureDLSS_G, "slDLSSGGetState",   impl_->slDLSSGGetState);
        if (!ok) caps_.dlssGSupported = false;
    }

    std::string summary;
    if (caps_.dlssRRSupported) summary += "DLSS-RR ";
    if (caps_.dlssSupported)   summary += "DLSS-SR ";
    if (caps_.reflexSupported && caps_.reflexLowLatencyOk) summary += "Reflex ";
    if (caps_.dlssGSupported)  summary += "DLSS-FG ";
    if (summary.empty()) summary = "Fallback (no SL features)";
    else if (!summary.empty() && summary.back() == ' ') summary.pop_back();
    caps_.statusSummary = summary;

    std::printf("[Streamline] Ready: %s (DLSS-RR=%d, DLSS-SR=%d, Reflex=%d, DLSS-FG=%d)\n",
                caps_.statusSummary.c_str(),
                caps_.dlssRRSupported ? 1 : 0,
                caps_.dlssSupported ? 1 : 0,
                (caps_.reflexSupported && caps_.reflexLowLatencyOk) ? 1 : 0,
                caps_.dlssGSupported ? 1 : 0);
    return true;
}

void StreamlineBridge::shutdown() {
    if (!impl_) return;
    if (caps_.initialized && impl_->slShutdown) {
        impl_->slShutdown();
    }
    if (impl_->module) {
        FreeLibrary(impl_->module);
        impl_->module = nullptr;
    }
    delete impl_;
    impl_ = nullptr;
    caps_ = StreamlineCaps{};
    deviceAttached_ = false;
}

bool StreamlineBridge::upgradeInterface(void** baseInterface) const {
    if (!impl_ || !caps_.initialized || !impl_->slUpgradeInterface || !baseInterface || !*baseInterface) {
        return false;
    }
    return impl_->slUpgradeInterface(baseInterface) == sl::Result::eOk;
}

bool StreamlineBridge::getNativeInterface(void* proxyInterface, void** outNativeInterface) const {
    if (!impl_ || !caps_.initialized || !impl_->slGetNativeInterface || !proxyInterface || !outNativeInterface) {
        return false;
    }
    *outNativeInterface = nullptr;
    return impl_->slGetNativeInterface(proxyInterface, outNativeInterface) == sl::Result::eOk && (*outNativeInterface != nullptr);
}

void StreamlineBridge::setReflexMode(u32 mode) {
    reflexMode_ = std::min(mode, 2u);
    if (!impl_ || !caps_.reflexSupported || !impl_->slReflexSetOptions) return;
    sl::ReflexOptions opt{};
    opt.mode = (reflexMode_ == 0u)
                   ? sl::ReflexMode::eOff
                   : (reflexMode_ == 1u ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eLowLatencyWithBoost);
    opt.frameLimitUs = 0;
    impl_->slReflexSetOptions(opt);
}

bool StreamlineBridge::beginFrame(u32 frameIndex, bool runReflexSleep) {
    if (!isReady() || !impl_->slGetNewFrameToken) return false;
    sl::FrameToken* tok = nullptr;
    if (impl_->slGetNewFrameToken(tok, &frameIndex) != sl::Result::eOk || !tok) {
        impl_->currentFrame = nullptr;
        return false;
    }
    impl_->currentFrame = tok;
    if (runReflexSleep && caps_.reflexSupported && impl_->slReflexSleep) {
        impl_->slReflexSleep(*tok);
    }
    if (caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::eSimulationStart, *tok);
    }
    return true;
}

void StreamlineBridge::markSimulationEnd() {
    if (impl_ && impl_->currentFrame && caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::eSimulationEnd, *impl_->currentFrame);
    }
}

void StreamlineBridge::markRenderSubmitStart() {
    if (impl_ && impl_->currentFrame && caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::eRenderSubmitStart, *impl_->currentFrame);
    }
}

void StreamlineBridge::markRenderSubmitEnd() {
    if (impl_ && impl_->currentFrame && caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::eRenderSubmitEnd, *impl_->currentFrame);
    }
}

void StreamlineBridge::markPresentStart() {
    if (impl_ && impl_->currentFrame && caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::ePresentStart, *impl_->currentFrame);
    }
}

void StreamlineBridge::markPresentEnd() {
    if (impl_ && impl_->currentFrame && caps_.pclSupported && impl_->slPCLSetMarker) {
        impl_->slPCLSetMarker(sl::PCLMarker::ePresentEnd, *impl_->currentFrame);
    }
}

bool StreamlineBridge::queryOptimalRenderSize(DlssQuality quality,
                                              bool useRayReconstruction,
                                              u32 outputW,
                                              u32 outputH,
                                              u32& outRenderW,
                                              u32& outRenderH) const {
    outRenderW = outputW;
    outRenderH = outputH;
    if (!isReady() || quality == DlssQuality::Off || outputW == 0 || outputH == 0) return false;

    if (useRayReconstruction && caps_.dlssRRSupported && impl_->slDLSSDGetOptimalSettings) {
        sl::DLSSDOptions opt{};
        opt.mode         = toSlDlssMode(quality);
        opt.outputWidth  = outputW;
        opt.outputHeight = outputH;
        sl::DLSSDOptimalSettings settings{};
        if (impl_->slDLSSDGetOptimalSettings(opt, settings) == sl::Result::eOk &&
            settings.optimalRenderWidth > 0 && settings.optimalRenderHeight > 0) {
            outRenderW = settings.optimalRenderWidth;
            outRenderH = settings.optimalRenderHeight;
            return true;
        }
        return false;
    }

    if (!useRayReconstruction && caps_.dlssSupported && impl_->slDLSSGetOptimalSettings) {
        sl::DLSSOptions opt{};
        opt.mode         = toSlDlssMode(quality);
        opt.outputWidth  = outputW;
        opt.outputHeight = outputH;
        sl::DLSSOptimalSettings settings{};
        if (impl_->slDLSSGetOptimalSettings(opt, settings) == sl::Result::eOk &&
            settings.optimalRenderWidth > 0 && settings.optimalRenderHeight > 0) {
            outRenderW = settings.optimalRenderWidth;
            outRenderH = settings.optimalRenderHeight;
            return true;
        }
        return false;
    }
    return false;
}

bool StreamlineBridge::setCommonConstants(u32 viewportId, const DlssCameraParams& cam) const {
    if (!isReady() || !impl_->currentFrame || !impl_->slSetConstants) return false;

    // Build clipToPrevClip = prevViewProj * Translate(camOff - prevCamOff) * invViewProj (exact camera-relative!)
    const Vec3f dCam = cam.cameraOffsetGpuOrigin - cam.prevCameraOffsetGpuOrigin;
    Mat4f deltaT = Mat4f::identity();
    deltaT.m[12] = dCam.x;
    deltaT.m[13] = dCam.y;
    deltaT.m[14] = dCam.z;
    const Mat4f clipToPrevClip = Mat4f::mul(cam.prevViewProjCameraRel, Mat4f::mul(deltaT, cam.invViewProjCameraRel));
    const Mat4f prevClipToClip = Mat4f::inverse(clipToPrevClip);

    sl::Constants c{};
    c.cameraViewToClip          = toSlMat4(cam.projReverseZ);
    c.clipToCameraView          = toSlMat4(cam.invProjReverseZ);
    c.clipToPrevClip            = toSlMat4(clipToPrevClip);
    c.prevClipToClip            = toSlMat4(prevClipToClip);
    c.jitterOffset              = sl::float2(cam.jitterPx.x, cam.jitterPx.y);
    c.mvecScale                 = sl::float2(1.0f, 1.0f); // Motion vectors are in UV space (prevUv - curUv)
    c.cameraPinholeOffset       = sl::float2(0.0f, 0.0f);
    c.cameraPos                 = sl::float3(cam.cameraOffsetGpuOrigin.x, cam.cameraOffsetGpuOrigin.y, cam.cameraOffsetGpuOrigin.z);
    c.cameraUp                  = sl::float3(cam.cameraUp.x, cam.cameraUp.y, cam.cameraUp.z);
    c.cameraRight               = sl::float3(cam.cameraRight.x, cam.cameraRight.y, cam.cameraRight.z);
    c.cameraFwd                 = sl::float3(cam.cameraForward.x, cam.cameraForward.y, cam.cameraForward.z);
    c.cameraNear                = cam.nearPlane;
    c.cameraFar                 = cam.farPlane;
    c.cameraFOV                 = cam.fovYRad;
    c.cameraAspectRatio         = cam.aspect;
    c.depthInverted             = sl::Boolean::eTrue;
    c.cameraMotionIncluded      = sl::Boolean::eTrue;
    c.motionVectors3D           = sl::Boolean::eFalse;
    c.reset                     = cam.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection    = sl::Boolean::eFalse;
    c.motionVectorsDilated      = sl::Boolean::eFalse;
    c.motionVectorsJittered     = sl::Boolean::eFalse;

    sl::ViewportHandle vp(viewportId);
    return impl_->slSetConstants(c, *impl_->currentFrame, vp) == sl::Result::eOk;
}

bool StreamlineBridge::evaluateDlssRR(Dx12Context& ctx,
                                      ID3D12GraphicsCommandList7* cmd,
                                      u32 viewportId,
                                      const DlssRRInputs& in) {
    if (!isReady() || !caps_.dlssRRSupported || !impl_->currentFrame || !cmd) return false;
    if (!in.noisyColor || !in.outputColor || !in.depth || !in.motionVectors ||
        !in.diffuseAlbedo || !in.specularAlbedo || !in.normalRoughness) {
        return false;
    }

    if (!setCommonConstants(viewportId, in.camera)) return false;

    sl::ViewportHandle vp(viewportId);

    // Camera-relative World -> View and View -> World matrices (matching Floating Origin normal/hit coordinates!)
    const Mat4f invView = Mat4f::inverse(in.camera.viewCameraRel);
    sl::DLSSDOptions opt{};
    opt.mode                   = toSlDlssMode(in.quality);
    opt.outputWidth            = in.outputWidth;
    opt.outputHeight           = in.outputHeight;
    opt.sharpness              = 0.0f;
    opt.preExposure            = 1.0f;
    opt.exposureScale          = 1.0f;
    opt.colorBuffersHDR        = sl::Boolean::eTrue;
    opt.normalRoughnessMode    = sl::DLSSDNormalRoughnessMode::ePacked;
    opt.worldToCameraView      = toSlMat4(in.camera.viewCameraRel);
    opt.cameraViewToWorld      = toSlMat4(invView);
    opt.alphaUpscalingEnabled  = sl::Boolean::eFalse;
    opt.dlaaPreset             = sl::DLSSDPreset::eDefault;
    opt.qualityPreset          = sl::DLSSDPreset::eDefault;
    opt.balancedPreset         = sl::DLSSDPreset::eDefault;
    opt.performancePreset      = sl::DLSSDPreset::eDefault;

    if (impl_->slDLSSDSetOptions(vp, opt) != sl::Result::eOk) return false;

    const sl::Extent inExt{0, 0, in.renderWidth, in.renderHeight};
    const sl::Extent outExt{0, 0, in.outputWidth, in.outputHeight};

    constexpr uint32_t kSrvState =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr uint32_t kUavState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

    sl::Resource rColorIn  (sl::ResourceType::eTex2d, in.noisyColor,      kSrvState);
    sl::Resource rColorOut (sl::ResourceType::eTex2d, in.outputColor,     kUavState);
    sl::Resource rDepth    (sl::ResourceType::eTex2d, in.depth,           kSrvState);
    sl::Resource rMvec     (sl::ResourceType::eTex2d, in.motionVectors,   kSrvState);
    sl::Resource rDiffAlb  (sl::ResourceType::eTex2d, in.diffuseAlbedo,   kSrvState);
    sl::Resource rSpecAlb  (sl::ResourceType::eTex2d, in.specularAlbedo,  kSrvState);
    sl::Resource rNormRgh  (sl::ResourceType::eTex2d, in.normalRoughness, kSrvState);
    sl::Resource rSpecHit  (sl::ResourceType::eTex2d, in.specHitDistance, kSrvState);

    std::vector<sl::ResourceTag> tags;
    tags.reserve(8);
    tags.emplace_back(&rColorIn, sl::kBufferTypeScalingInputColor,  sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    tags.emplace_back(&rColorOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outExt);
    tags.emplace_back(&rDepth,   sl::kBufferTypeDepth,              sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    tags.emplace_back(&rMvec,    sl::kBufferTypeMotionVectors,      sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    tags.emplace_back(&rDiffAlb, sl::kBufferTypeAlbedo,             sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    tags.emplace_back(&rSpecAlb, sl::kBufferTypeSpecularAlbedo,     sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    tags.emplace_back(&rNormRgh, sl::kBufferTypeNormalRoughness,    sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    if (in.specHitDistance) {
        tags.emplace_back(&rSpecHit, sl::kBufferTypeSpecularHitDistance, sl::ResourceLifecycle::eValidUntilEvaluate, &inExt);
    }

    if (impl_->slSetTagForFrame(*impl_->currentFrame, vp, tags.data(), static_cast<uint32_t>(tags.size()), cmd) != sl::Result::eOk) {
        return false;
    }

    const sl::BaseStructure* inputs[] = {&vp};
    const sl::Result evalRes = impl_->slEvaluateFeature(sl::kFeatureDLSS_RR, *impl_->currentFrame, inputs, 1, cmd);

    // Mandatory under eDisableCLStateTracking / eUseManualHooking: restore our descriptor heap & global root signature!
    restoreBindlessCommandListState(ctx, cmd);
    return evalRes == sl::Result::eOk;
}

bool StreamlineBridge::evaluateDlssSR(Dx12Context& ctx,
                                      ID3D12GraphicsCommandList7* cmd,
                                      u32 viewportId,
                                      const DlssSRInputs& in) {
    if (!isReady() || !caps_.dlssSupported || !impl_->currentFrame || !cmd) return false;
    if (!in.inputColor || !in.outputColor || !in.depth || !in.motionVectors) return false;

    if (!setCommonConstants(viewportId, in.camera)) return false;

    sl::ViewportHandle vp(viewportId);
    sl::DLSSOptions opt{};
    opt.mode                  = toSlDlssMode(in.quality);
    opt.outputWidth           = in.outputWidth;
    opt.outputHeight          = in.outputHeight;
    opt.preExposure           = 1.0f;
    opt.exposureScale         = 1.0f;
    opt.colorBuffersHDR       = in.hdrInput ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    opt.useAutoExposure       = sl::Boolean::eTrue;
    opt.alphaUpscalingEnabled = sl::Boolean::eFalse;
    opt.dlaaPreset            = sl::DLSSPreset::eDefault;
    opt.qualityPreset         = sl::DLSSPreset::eDefault;
    opt.balancedPreset        = sl::DLSSPreset::eDefault;
    opt.performancePreset     = sl::DLSSPreset::eDefault;

    if (impl_->slDLSSSetOptions(vp, opt) != sl::Result::eOk) return false;

    const sl::Extent inExt{0, 0, in.renderWidth, in.renderHeight};
    const sl::Extent outExt{0, 0, in.outputWidth, in.outputHeight};

    constexpr uint32_t kSrvState =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr uint32_t kUavState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

    sl::Resource rColorIn (sl::ResourceType::eTex2d, in.inputColor,    kSrvState);
    sl::Resource rColorOut(sl::ResourceType::eTex2d, in.outputColor,   kUavState);
    sl::Resource rDepth   (sl::ResourceType::eTex2d, in.depth,         kSrvState);
    sl::Resource rMvec    (sl::ResourceType::eTex2d, in.motionVectors, kSrvState);

    sl::ResourceTag tags[] = {
        {&rColorIn,  sl::kBufferTypeScalingInputColor,  sl::ResourceLifecycle::eValidUntilEvaluate, &inExt},
        {&rColorOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outExt},
        {&rDepth,    sl::kBufferTypeDepth,              sl::ResourceLifecycle::eValidUntilEvaluate, &inExt},
        {&rMvec,     sl::kBufferTypeMotionVectors,      sl::ResourceLifecycle::eValidUntilEvaluate, &inExt},
    };
    if (impl_->slSetTagForFrame(*impl_->currentFrame, vp, tags, _countof(tags), cmd) != sl::Result::eOk) {
        return false;
    }

    const sl::BaseStructure* inputs[] = {&vp};
    const sl::Result evalRes = impl_->slEvaluateFeature(sl::kFeatureDLSS, *impl_->currentFrame, inputs, 1, cmd);

    restoreBindlessCommandListState(ctx, cmd);
    return evalRes == sl::Result::eOk;
}

void StreamlineBridge::freeViewportResources(u32 viewportId) {
    if (!isReady() || !impl_->slFreeResources) return;
    sl::ViewportHandle vp(viewportId);
    if (caps_.dlssRRSupported) impl_->slFreeResources(sl::kFeatureDLSS_RR, vp);
    if (caps_.dlssSupported)   impl_->slFreeResources(sl::kFeatureDLSS, vp);
}

u64 StreamlineBridge::estimatedDlssRRVramBytes(u32 viewportId) const {
    if (!isReady() || !caps_.dlssRRSupported || !impl_->slDLSSDGetState) return 0;
    sl::ViewportHandle vp(viewportId);
    sl::DLSSDState st{};
    if (impl_->slDLSSDGetState(vp, st) == sl::Result::eOk) {
        return st.estimatedVRAMUsageInBytes;
    }
    return 0;
}

} // namespace frame::gpu
