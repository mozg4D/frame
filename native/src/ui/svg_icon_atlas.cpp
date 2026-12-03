#include "ui/svg_icon_atlas.hpp"

#include <d2d1_3.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace frame::ui {

namespace {

bool createMemoryStreamFromUtf8(const char* utf8, gpu::ComPtr<IStream>& outStream) {
    if (!utf8) return false;
    const size_t len = std::strlen(utf8);
    if (len == 0) return false;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!hMem) return false;
    void* ptr = GlobalLock(hMem);
    if (!ptr) {
        GlobalFree(hMem);
        return false;
    }
    std::memcpy(ptr, utf8, len);
    GlobalUnlock(hMem);
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &outStream))) {
        GlobalFree(hMem);
        return false;
    }
    return true;
}

void convertPbgraToStraightRgba(const u8* srcPbgra, u32 srcStride, u8* dstRgba, u32 width, u32 height) {
    for (u32 y = 0; y < height; ++y) {
        const u8* s = srcPbgra + static_cast<size_t>(y) * srcStride;
        u8*       d = dstRgba  + static_cast<size_t>(y) * width * 4u;
        for (u32 x = 0; x < width; ++x) {
            const u8 b = s[x * 4 + 0];
            const u8 g = s[x * 4 + 1];
            const u8 r = s[x * 4 + 2];
            const u8 a = s[x * 4 + 3];
            if (a == 0) {
                d[x * 4 + 0] = 0;
                d[x * 4 + 1] = 0;
                d[x * 4 + 2] = 0;
                d[x * 4 + 3] = 0;
            } else if (a == 255) {
                d[x * 4 + 0] = r;
                d[x * 4 + 1] = g;
                d[x * 4 + 2] = b;
                d[x * 4 + 3] = 255;
            } else {
                const u32 invA = (255u * 256u + a / 2u) / a;
                d[x * 4 + 0] = static_cast<u8>(std::min<u32>(255u, (static_cast<u32>(r) * invA) >> 8u));
                d[x * 4 + 1] = static_cast<u8>(std::min<u32>(255u, (static_cast<u32>(g) * invA) >> 8u));
                d[x * 4 + 2] = static_cast<u8>(std::min<u32>(255u, (static_cast<u32>(b) * invA) >> 8u));
                d[x * 4 + 3] = a;
            }
        }
    }
}

} // namespace

bool SvgIconAtlas::init(gpu::Dx12Context& ctx) {
    ctx_ = &ctx;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    cpuAtlas_.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4u, 0u);
    gpuAtlas_ = ctx.createTexture2D(
        kAtlasSize, kAtlasSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"UiSvgIconAtlas");

    gpuAtlas_.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    ctx.device()->CreateShaderResourceView(gpuAtlas_.resource.Get(), &srv, ctx.bindlessHeap().cpu(gpuAtlas_.srvIndex));

    atlasUploadedOnce_ = false;
    currentScale_      = 0.0f;
    ensureScale(1.0f);
    return true;
}

void SvgIconAtlas::shutdown() {
    if (ctx_) ctx_->destroyTexture(gpuAtlas_);
    cpuAtlas_.clear();
    entries_.fill({});
    currentScale_      = 0.0f;
    rasterizedCount_   = 0;
    dirty_             = false;
    atlasUploadedOnce_ = false;
    ctx_               = nullptr;
}

void SvgIconAtlas::ensureScale(f32 scale) {
    scale = std::clamp(scale, 0.5f, 3.0f);
    if (currentScale_ > 0.0f && std::abs(scale - currentScale_) < 0.01f) return;
    if (rebuildAtScale(scale)) {
        currentScale_ = scale;
        dirty_        = true;
    }
}

bool SvgIconAtlas::rebuildAtScale(f32 scale) {
    gpu::ComPtr<IWICImagingFactory> wicFactory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory)))) {
        return false;
    }

    gpu::ComPtr<ID2D1Factory6> d2dFactory;
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory6), &opts,
                                 reinterpret_cast<void**>(d2dFactory.GetAddressOf())))) {
        return false;
    }

    gpu::ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wicFactory->CreateBitmap(kAtlasSize, kAtlasSize, GUID_WICPixelFormat32bppPBGRA,
                                        WICBitmapCacheOnLoad, &wicBmp))) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    gpu::ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBmp.Get(), &rtProps, &rt))) {
        return false;
    }

    gpu::ComPtr<ID2D1DeviceContext5> dc5;
    if (FAILED(rt.As(&dc5))) {
        return false;
    }

    dc5->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc5->BeginDraw();
    dc5->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    entries_.fill({});
    u32 shelfX = 2;
    u32 shelfY = 2;
    u32 shelfH = 0;
    u32 count  = 0;

    const f32 invAtlas = 1.0f / static_cast<f32>(kAtlasSize);
    const size_t total = static_cast<size_t>(IconId::Count);

    for (size_t i = 0; i < total; ++i) {
        const SvgIconSpec& spec = getSvgIconSpec(static_cast<IconId>(i));
        const u32 pw = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.widthDip) * scale)));
        const u32 ph = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.heightDip) * scale)));

        if (shelfX + pw + 2u >= kAtlasSize) {
            shelfX = 2;
            shelfY += shelfH + 2u;
            shelfH = 0;
        }
        if (shelfY + ph + 2u >= kAtlasSize) break;

        gpu::ComPtr<IStream> stream;
        if (!createMemoryStreamFromUtf8(spec.svgXml, stream)) continue;

        gpu::ComPtr<ID2D1SvgDocument> svgDoc;
        const D2D1_SIZE_F vpSize = D2D1::SizeF(static_cast<f32>(spec.widthDip), static_cast<f32>(spec.heightDip));
        if (FAILED(dc5->CreateSvgDocument(stream.Get(), vpSize, &svgDoc)) || !svgDoc) {
            continue;
        }

        const D2D1_RECT_F clipR = D2D1::RectF(
            static_cast<f32>(shelfX),
            static_cast<f32>(shelfY),
            static_cast<f32>(shelfX + pw),
            static_cast<f32>(shelfY + ph));
        dc5->PushAxisAlignedClip(clipR, D2D1_ANTIALIAS_MODE_ALIASED);
        dc5->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(static_cast<f32>(shelfX), static_cast<f32>(shelfY)));
        dc5->DrawSvgDocument(svgDoc.Get());
        dc5->SetTransform(D2D1::Matrix3x2F::Identity());
        dc5->PopAxisAlignedClip();

        IconAtlasEntry& e = entries_[i];
        e.uvRect   = {
            static_cast<f32>(shelfX) * invAtlas,
            static_cast<f32>(shelfY) * invAtlas,
            static_cast<f32>(shelfX + pw) * invAtlas,
            static_cast<f32>(shelfY + ph) * invAtlas
        };
        e.widthPx  = static_cast<f32>(pw);
        e.heightPx = static_cast<f32>(ph);
        e.valid    = true;
        ++count;

        shelfX += pw + 2u;
        shelfH = std::max(shelfH, ph);
    }

    if (FAILED(dc5->EndDraw())) {
        return false;
    }

    WICRect lockRect{0, 0, static_cast<INT>(kAtlasSize), static_cast<INT>(kAtlasSize)};
    gpu::ComPtr<IWICBitmapLock> lock;
    if (FAILED(wicBmp->Lock(&lockRect, WICBitmapLockRead, &lock))) {
        return false;
    }

    UINT stride = 0;
    UINT bufSz  = 0;
    BYTE* ptr   = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bufSz, &ptr)) || !ptr) {
        return false;
    }

    if (cpuAtlas_.size() != static_cast<size_t>(kAtlasSize) * kAtlasSize * 4u) {
        cpuAtlas_.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4u, 0u);
    }
    convertPbgraToStraightRgba(ptr, stride, cpuAtlas_.data(), kAtlasSize, kAtlasSize);
    rasterizedCount_ = count;
    return count > 0;
}

void SvgIconAtlas::syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    if (!dirty_ || !ctx_) return;
    dirty_ = false;

    const u32 srcRowBytes = kAtlasSize * 4u;
    const u32 rowPitch    = alignUpU32(srcRowBytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 totalBytes  = static_cast<u64>(rowPitch) * kAtlasSize;

    auto alloc = ctx_->allocFrameUpload(frameIdx, totalBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    auto* dst = static_cast<u8*>(alloc.cpu);
    for (u32 y = 0; y < kAtlasSize; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * rowPitch,
                    cpuAtlas_.data() + static_cast<size_t>(y) * srcRowBytes,
                    srcRowBytes);
    }

    auto pre = gpu::Dx12Context::makeTextureBarrier(
        gpuAtlas_.resource.Get(),
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_SYNC_COPY,
        atlasUploadedOnce_ ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_COMMON,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        atlasUploadedOnce_ ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON,
        D3D12_BARRIER_LAYOUT_COPY_DEST);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&pre, 1});

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource                          = alloc.resource;
    src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset             = alloc.offset;
    src.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width    = kAtlasSize;
    src.PlacedFootprint.Footprint.Height   = kAtlasSize;
    src.PlacedFootprint.Footprint.Depth    = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource        = gpuAtlas_.resource.Get();
    dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &src, nullptr);

    auto post = gpu::Dx12Context::makeTextureBarrier(
        gpuAtlas_.resource.Get(),
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
        D3D12_BARRIER_LAYOUT_COPY_DEST,
        D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&post, 1});
    atlasUploadedOnce_ = true;
}

bool SvgIconAtlas::testRasterizeIconCpu(IconId id, f32 scale, u32& outNonZeroPixels) {
    outNonZeroPixels = 0;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    const SvgIconSpec& spec = getSvgIconSpec(id);
    const u32 pw = std::max<u32>(1u, static_cast<u32>(std::ceil(spec.widthDip * scale)));
    const u32 ph = std::max<u32>(1u, static_cast<u32>(std::ceil(spec.heightDip * scale)));

    gpu::ComPtr<IWICImagingFactory> wicFactory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory)))) {
        return false;
    }
    gpu::ComPtr<ID2D1Factory6> d2dFactory;
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory6), &opts,
                                 reinterpret_cast<void**>(d2dFactory.GetAddressOf())))) {
        return false;
    }
    gpu::ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wicFactory->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wicBmp))) {
        return false;
    }
    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    gpu::ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBmp.Get(), &rtProps, &rt))) return false;
    gpu::ComPtr<ID2D1DeviceContext5> dc5;
    if (FAILED(rt.As(&dc5))) return false;

    gpu::ComPtr<IStream> stream;
    if (!createMemoryStreamFromUtf8(spec.svgXml, stream)) return false;
    gpu::ComPtr<ID2D1SvgDocument> svgDoc;
    if (FAILED(dc5->CreateSvgDocument(stream.Get(), D2D1::SizeF(spec.widthDip, spec.heightDip), &svgDoc)) || !svgDoc) {
        return false;
    }

    dc5->BeginDraw();
    dc5->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc5->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    dc5->DrawSvgDocument(svgDoc.Get());
    if (FAILED(dc5->EndDraw())) return false;

    WICRect lockR{0, 0, static_cast<INT>(pw), static_cast<INT>(ph)};
    gpu::ComPtr<IWICBitmapLock> lock;
    if (FAILED(wicBmp->Lock(&lockR, WICBitmapLockRead, &lock))) return false;
    UINT stride = 0, sz = 0;
    BYTE* ptr = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&sz, &ptr)) || !ptr) return false;
    for (u32 y = 0; y < ph; ++y) {
        const u8* row = ptr + static_cast<size_t>(y) * stride;
        for (u32 x = 0; x < pw; ++x) {
            if (row[x * 4 + 3] > 8) ++outNonZeroPixels;
        }
    }
    return true;
}

} // namespace frame::ui
