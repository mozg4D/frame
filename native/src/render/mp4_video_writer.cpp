#include "render/mp4_video_writer.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <objbase.h>

#include <algorithm>
#include <cstring>

namespace frame::render {

namespace {

void writeLe32(std::ofstream& f, u32 v) {
    const u8 b[4] = {
        static_cast<u8>(v & 0xFFu),
        static_cast<u8>((v >> 8) & 0xFFu),
        static_cast<u8>((v >> 16) & 0xFFu),
        static_cast<u8>((v >> 24) & 0xFFu)
    };
    f.write(reinterpret_cast<const char*>(b), 4);
}

void writeLe16(std::ofstream& f, u16 v) {
    const u8 b[2] = {static_cast<u8>(v & 0xFFu), static_cast<u8>((v >> 8) & 0xFFu)};
    f.write(reinterpret_cast<const char*>(b), 2);
}

void writeFourCc(std::ofstream& f, const char cc[4]) {
    f.write(cc, 4);
}

} // namespace

Mp4VideoWriter::~Mp4VideoWriter() {
    if (open_) cancel();
    stopEncoder();
}

// The caller can be a Win32 STA. All COM and sink operations, including
// failure cleanup, belong to one MTA. Synchronous submission bounds the queue
// and keeps the caller's scratch frame alive until WriteSample returns.
bool Mp4VideoWriter::onEncoder(std::function<bool()> job) {
    if (!encoder_.joinable()) {
        stopping_ = false;
        encoder_ = std::thread([this] {
            for (;;) {
                std::unique_lock lock(mutex_);
                available_.wait(lock, [&] { return stopping_ || pending_.valid(); });
                if (stopping_) break;
                auto task = std::move(pending_);
                lock.unlock();
                task();
            }
            releaseMf();
        });
    }
    std::packaged_task<bool()> task(std::move(job));
    auto result = task.get_future();
    {
        std::lock_guard lock(mutex_);
        pending_ = std::move(task);
    }
    available_.notify_one();
    return result.get();
}

void Mp4VideoWriter::stopEncoder() {
    if (!encoder_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    available_.notify_one();
    encoder_.join();
}

void Mp4VideoWriter::releaseMf() {
    if (sinkWriter_) {
        sinkWriter_->Release();
        sinkWriter_ = nullptr;
    }
    if (mfStarted_) {
        MFShutdown();
        mfStarted_ = false;
    }
    if (comInited_) {
        CoUninitialize();
        comInited_ = false;
    }
}

bool Mp4VideoWriter::openMediaFoundation(const std::filesystem::path& path, std::string* outError) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        comInited_ = true;
    } else {
        if (outError) *outError = "CoInitializeEx failed";
        return false;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) {
        if (outError) *outError = "MFStartup failed";
        releaseMf();
        return false;
    }
    mfStarted_ = true;

    IMFAttributes* attrs = nullptr;
    hr = MFCreateAttributes(&attrs, 2);
    if (SUCCEEDED(hr) && attrs) {
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    }

    IMFSinkWriter* writer = nullptr;
    const std::wstring wpath = path.wstring();
    hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs, &writer);
    if (attrs) attrs->Release();
    if (FAILED(hr) || !writer) {
        if (outError) *outError = "MFCreateSinkWriterFromURL failed";
        releaseMf();
        return false;
    }
    sinkWriter_ = writer;

    const auto setFrame = [&](IMFMediaType* type) {
        HRESULT status = MFSetAttributeSize(type, MF_MT_FRAME_SIZE, encW_, encH_);
        if (SUCCEEDED(status) && (encW_ != srcW_ || encH_ != srcH_)) {
            MFVideoArea crop{};
            crop.Area = {static_cast<LONG>(srcW_), static_cast<LONG>(srcH_)};
            status = type->SetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<const UINT8*>(&crop), sizeof(crop));
        }
        return status;
    };
    // Configure H.264 output media type
    IMFMediaType* outType = nullptr;
    hr = MFCreateMediaType(&outType);
    if (SUCCEEDED(hr)) hr = outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (SUCCEEDED(hr)) {
        const u64 pxPerSec = static_cast<u64>(encW_) * static_cast<u64>(encH_) * static_cast<u64>(fps_);
        const UINT32 bitrate = static_cast<UINT32>(std::clamp<u64>(pxPerSec / 4ull, 4000000ull, 40000000ull));
        hr = outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    }
    if (SUCCEEDED(hr)) hr = outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = setFrame(outType);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(outType, MF_MT_FRAME_RATE, fps_, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(outType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);

    DWORD streamIdx = 0;
    if (SUCCEEDED(hr)) hr = sinkWriter_->AddStream(outType, &streamIdx);
    if (outType) outType->Release();
    if (FAILED(hr)) {
        if (outError) *outError = "H.264 output stream setup failed";
        releaseMf();
        return false;
    }
    streamIdx_ = streamIdx;

    // Configure top-down RGB32 (BGRA) input media type
    IMFMediaType* inType = nullptr;
    hr = MFCreateMediaType(&inType);
    if (SUCCEEDED(hr)) hr = inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (SUCCEEDED(hr)) hr = inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = setFrame(inType);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(inType, MF_MT_FRAME_RATE, fps_, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = inType->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(static_cast<INT32>(encW_ * 4u)));
    if (SUCCEEDED(hr)) hr = sinkWriter_->SetInputMediaType(streamIdx_, inType, nullptr);
    if (inType) inType->Release();
    if (FAILED(hr)) {
        if (outError) *outError = "RGB32 input stream setup failed";
        releaseMf();
        return false;
    }

    hr = sinkWriter_->BeginWriting();
    if (FAILED(hr)) {
        if (outError) *outError = "IMFSinkWriter::BeginWriting failed";
        releaseMf();
        return false;
    }

    scratchBgra_.assign(static_cast<size_t>(encW_) * static_cast<size_t>(encH_) * 4u, 0u);
    return true;
}

bool Mp4VideoWriter::openStreamingAvi(const std::filesystem::path& path, std::string* outError) {
    if (srcW_ > 32767u || srcH_ > 32767u) {
        if (outError) *outError = "AVI frame exceeds the signed 16-bit stream rectangle";
        return false;
    }
    aviFile_.open(path, std::ios::binary | std::ios::trunc);
    if (!aviFile_) {
        if (outError) *outError = "Cannot open AVI fallback output file";
        return false;
    }
    const u32 rowBytes = ((srcW_ * 3u) + 3u) & ~3u;
    const u32 imgBytes = rowBytes * srcH_;
    const u32 usPerFrame = std::max<u32>(1u, 1000000u / std::max<u32>(fps_, 1u));

    // RIFF AVI header with patched sizes on finalize()
    writeFourCc(aviFile_, "RIFF");
    aviRiffSizePos_ = static_cast<u64>(aviFile_.tellp());
    writeLe32(aviFile_, 0u);
    writeFourCc(aviFile_, "AVI ");

    // hdrl LIST (fixed 192 bytes)
    writeFourCc(aviFile_, "LIST");
    writeLe32(aviFile_, 192u);
    writeFourCc(aviFile_, "hdrl");

    // avih (56 bytes)
    writeFourCc(aviFile_, "avih");
    writeLe32(aviFile_, 56u);
    writeLe32(aviFile_, usPerFrame);
    writeLe32(aviFile_, static_cast<u32>(std::min<u64>(u64(imgBytes) * fps_, UINT32_MAX)));
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 0x10u); // AVIF_HASINDEX
    aviTotalFramesPos1_ = static_cast<u64>(aviFile_.tellp());
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 1u);
    writeLe32(aviFile_, imgBytes);
    writeLe32(aviFile_, srcW_);
    writeLe32(aviFile_, srcH_);
    writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u);

    // strl LIST (116 bytes)
    writeFourCc(aviFile_, "LIST");
    writeLe32(aviFile_, 116u);
    writeFourCc(aviFile_, "strl");

    // strh (56 bytes)
    writeFourCc(aviFile_, "strh");
    writeLe32(aviFile_, 56u);
    writeFourCc(aviFile_, "vids");
    writeFourCc(aviFile_, "DIB ");
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, 1u);
    writeLe32(aviFile_, fps_);
    writeLe32(aviFile_, 0u);
    aviTotalFramesPos2_ = static_cast<u64>(aviFile_.tellp());
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, imgBytes);
    writeLe32(aviFile_, 10000u);
    writeLe32(aviFile_, 0u);
    writeLe16(aviFile_, 0u); writeLe16(aviFile_, 0u);
    writeLe16(aviFile_, static_cast<u16>(srcW_));
    writeLe16(aviFile_, static_cast<u16>(srcH_));

    // strf BITMAPINFOHEADER (40 bytes)
    writeFourCc(aviFile_, "strf");
    writeLe32(aviFile_, 40u);
    writeLe32(aviFile_, 40u);
    writeLe32(aviFile_, srcW_);
    writeLe32(aviFile_, srcH_);
    writeLe16(aviFile_, 1u);
    writeLe16(aviFile_, 24u);
    writeLe32(aviFile_, 0u);
    writeLe32(aviFile_, imgBytes);
    writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u); writeLe32(aviFile_, 0u);

    // movi LIST
    writeFourCc(aviFile_, "LIST");
    aviMoviSizePos_ = static_cast<u64>(aviFile_.tellp());
    writeLe32(aviFile_, 4u);
    writeFourCc(aviFile_, "movi");
    aviMoviBytes_ = 4u;
    aviRowBgr_.assign(rowBytes, 0u);
    return aviFile_.good();
}

bool Mp4VideoWriter::open(const std::filesystem::path& path,
                          u32 width,
                          u32 height,
                          u32 fps,
                          std::filesystem::path* outActualPath,
                          std::string* outError) {
    if (open_) cancel();
    if (width < 2u || height < 2u || width > 65535u || height > 65535u ||
        u64(std::max(16u, (width + 1u) & ~1u)) * std::max(16u, (height + 1u) & ~1u) * 4u > UINT32_MAX) {
        if (outError) *outError = "Invalid video dimensions";
        return false;
    }

    srcW_       = width;
    srcH_       = height;
    encW_       = std::max<u32>(16u, (width + 1u) & ~1u);
    encH_       = std::max<u32>(16u, (height + 1u) & ~1u);
    fps_        = std::clamp<u32>(fps, 1u, 120u);
    frameCount_ = 0u;
    aviFallback_ = false;
    actualPath_  = path;

    std::string mfErr;
    const bool wantsAvi = (path.extension() == ".avi" || path.extension() == ".AVI");
    if (!wantsAvi && onEncoder([&] { return openMediaFoundation(path, &mfErr); })) {
        open_ = true;
        if (outActualPath) *outActualPath = actualPath_;
        return true;
    }

    stopEncoder();
    // Fallback to streaming O(1)-RAM AVI if MF H.264 encoder is unavailable
    std::filesystem::path aviPath = path;
    if (!wantsAvi) aviPath.replace_extension(".avi");
    actualPath_  = aviPath;
    aviFallback_ = true;
    if (openStreamingAvi(aviPath, outError)) {
        open_ = true;
        if (outActualPath) *outActualPath = actualPath_;
        return true;
    }
    if (outError && !mfErr.empty()) *outError = mfErr + " (and AVI fallback failed)";
    return false;
}

bool Mp4VideoWriter::writeFrameRgba(const u8* rgba, u32 width, u32 height) {
    if (!open_ || !rgba || width == 0 || height == 0) return false;

    if (aviFallback_) {
        const u32 rowBytes = ((srcW_ * 3u) + 3u) & ~3u;
        const u32 imgBytes = rowBytes * srcH_;
        // Guard RIFF AVI 1.0 32-bit size limit (~4 GiB) cleanly
        const u64 projected = aviMoviSizePos_ + 4 + aviMoviBytes_ + 8 + imgBytes + 8 + 16ull * (frameCount_ + 1);
        if (projected - 8 > UINT32_MAX) return false;
        writeFourCc(aviFile_, "00db");
        writeLe32(aviFile_, imgBytes);
        const u32 copyW = std::min(width, srcW_);
        const u32 copyH = std::min(height, srcH_);
        for (u32 y = 0; y < srcH_; ++y) {
            const u32 srcY = srcH_ - 1u - y; // Bottom-up DIB
            std::fill(aviRowBgr_.begin(), aviRowBgr_.end(), static_cast<u8>(0));
            if (srcY < copyH) {
                const u8* row = rgba + static_cast<size_t>(srcY) * static_cast<size_t>(width) * 4u;
                for (u32 x = 0; x < copyW; ++x) {
                    aviRowBgr_[x * 3u + 0u] = row[x * 4u + 2u];
                    aviRowBgr_[x * 3u + 1u] = row[x * 4u + 1u];
                    aviRowBgr_[x * 3u + 2u] = row[x * 4u + 0u];
                }
            }
            aviFile_.write(reinterpret_cast<const char*>(aviRowBgr_.data()), rowBytes);
        }
        aviMoviBytes_ += 8ull + static_cast<u64>(imgBytes);
        ++frameCount_;
        return aviFile_.good();
    }

    // Convert RGBA -> BGRA top-down into reusable scratch buffer (O(1) RAM across all frames!)
    // Crop to the authored rectangle and extend the last pixel into the
    // encoder's even-sized padding so 4:2:0 filtering cannot add a black rim.
    const u32 copyW = std::min(width, srcW_);
    const u32 copyH = std::min(height, srcH_);
    for (u32 y = 0; y < encH_; ++y) {
        const u8* srcRow = rgba + size_t(std::min(y, copyH - 1)) * width * 4;
        u8* dstRow = scratchBgra_.data() + size_t(y) * encW_ * 4;
        for (u32 x = 0; x < encW_; ++x) {
            const auto* pixel = srcRow + 4 * std::min(x, copyW - 1);
            dstRow[x * 4u + 0u] = pixel[2];
            dstRow[x * 4u + 1u] = pixel[1];
            dstRow[x * 4u + 2u] = pixel[0];
            dstRow[x * 4u + 3u] = 255u;                // X/A
        }
    }

    return onEncoder([this] { return writeMediaFrame(); });
}

bool Mp4VideoWriter::writeMediaFrame() {
    const DWORD cbBuffer = static_cast<DWORD>(scratchBgra_.size());
    IMFMediaBuffer* buf = nullptr;
    HRESULT hr = MFCreateMemoryBuffer(cbBuffer, &buf);
    if (FAILED(hr) || !buf) return false;

    BYTE* dstPtr = nullptr;
    hr = buf->Lock(&dstPtr, nullptr, nullptr);
    if (SUCCEEDED(hr) && dstPtr) {
        std::memcpy(dstPtr, scratchBgra_.data(), cbBuffer);
        buf->Unlock();
        buf->SetCurrentLength(cbBuffer);
    } else {
        buf->Release();
        return false;
    }

    IMFSample* sample = nullptr;
    hr = MFCreateSample(&sample);
    if (FAILED(hr) || !sample) {
        buf->Release();
        return false;
    }
    sample->AddBuffer(buf);
    buf->Release();

    const LONGLONG frameDur100ns = 10000000LL / static_cast<LONGLONG>(fps_);
    const LONGLONG pts100ns      = static_cast<LONGLONG>(frameCount_) * frameDur100ns;
    sample->SetSampleTime(pts100ns);
    sample->SetSampleDuration(frameDur100ns);

    hr = sinkWriter_->WriteSample(streamIdx_, sample);
    sample->Release();
    if (FAILED(hr)) return false;

    ++frameCount_;
    return true;
}

bool Mp4VideoWriter::finalize() {
    if (!open_) return false;
    bool ok = true;
    if (aviFallback_) {
        // Constant-size uncompressed chunks need no in-memory index.
        const u32 bytes = ((srcW_ * 3u + 3u) & ~3u) * srcH_;
        writeFourCc(aviFile_, "idx1");
        writeLe32(aviFile_, 16u * frameCount_);
        for (u32 i = 0; i < frameCount_; ++i) {
            writeFourCc(aviFile_, "00db");
            writeLe32(aviFile_, 0x10u); // AVIIF_KEYFRAME
            writeLe32(aviFile_, 4u + i * (bytes + 8u));
            writeLe32(aviFile_, bytes);
        }
        const u64 endPos = static_cast<u64>(aviFile_.tellp());
        const u32 riffSz = static_cast<u32>(std::min<u64>(endPos - 8ull, 0xFFFFFFFFull));
        const u32 moviSz = static_cast<u32>(std::min<u64>(aviMoviBytes_, 0xFFFFFFFFull));
        aviFile_.seekp(static_cast<std::streamoff>(aviRiffSizePos_));
        writeLe32(aviFile_, riffSz);
        aviFile_.seekp(static_cast<std::streamoff>(aviTotalFramesPos1_));
        writeLe32(aviFile_, frameCount_);
        aviFile_.seekp(static_cast<std::streamoff>(aviTotalFramesPos2_));
        writeLe32(aviFile_, frameCount_);
        aviFile_.seekp(static_cast<std::streamoff>(aviMoviSizePos_));
        writeLe32(aviFile_, moviSz);
        aviFile_.flush();
        ok = aviFile_.good();
        aviFile_.close();
    } else {
        ok = onEncoder([this] { return SUCCEEDED(sinkWriter_->Finalize()); });
        stopEncoder();
    }
    open_ = false;
    scratchBgra_.clear();
    aviRowBgr_.clear();
    return ok;
}

void Mp4VideoWriter::cancel() {
    if (!open_) return;
    if (aviFallback_) {
        aviFile_.close();
    } else {
        stopEncoder();
    }
    open_ = false;
    scratchBgra_.clear();
    aviRowBgr_.clear();
    std::error_code ec;
    if (!actualPath_.empty()) std::filesystem::remove(actualPath_, ec);
}

} // namespace frame::render
