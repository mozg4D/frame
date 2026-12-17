#pragma once

#include "core/types.hpp"

#include <condition_variable>
#include <future>
#include <functional>
#include <thread>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

struct IMFSinkWriter;

namespace frame::render {

// Zero-dependency streaming H.264 MP4 video encoder powered by Windows Media Foundation
// (O(1) RAM regardless of clip length, fixed 60 fps, with streaming uncompressed AVI fallback).
class Mp4VideoWriter {
public:
    Mp4VideoWriter() = default;
    ~Mp4VideoWriter();

    Mp4VideoWriter(const Mp4VideoWriter&) = delete;
    Mp4VideoWriter& operator=(const Mp4VideoWriter&) = delete;

    // Opens an MP4 (H.264) stream at `path`. If Media Foundation H.264 is unavailable on the host,
    // falls back to streaming AVI at `outActualPath` (replacing extension with .avi).
    bool open(const std::filesystem::path& path,
              u32 width,
              u32 height,
              u32 fps,
              std::filesystem::path* outActualPath = nullptr,
              std::string* outError = nullptr);

    // Encodes one top-down RGBA8 frame (`width * height * 4` bytes) directly to disk in O(1) RAM.
    bool writeFrameRgba(const u8* rgba, u32 width, u32 height);

    // Finalizes the container and flushes headers/moov/idx1.
    bool finalize();

    // Aborts and deletes any partial output file.
    void cancel();

    bool isOpen() const { return open_; }
    bool isMp4() const { return open_ && !aviFallback_; }
    u32  framesWritten() const { return frameCount_; }
    const std::filesystem::path& actualPath() const { return actualPath_; }

private:
    bool openMediaFoundation(const std::filesystem::path& path, std::string* outError);
    bool openStreamingAvi(const std::filesystem::path& path, std::string* outError);
    void releaseMf();
    bool writeMediaFrame();
    bool onEncoder(std::function<bool()> job);
    void stopEncoder();

    std::mutex mutex_;
    std::condition_variable available_;
    std::packaged_task<bool()> pending_;
    std::thread encoder_;
    bool stopping_ = false;

    bool                  open_        = false;
    bool                  aviFallback_ = false;
    bool                  comInited_   = false;
    bool                  mfStarted_   = false;
    u32                   srcW_        = 0;
    u32                   srcH_        = 0;
    u32                   encW_        = 0;
    u32                   encH_        = 0;
    u32                   fps_         = 60;
    u32                   frameCount_  = 0;
    std::filesystem::path actualPath_;

    IMFSinkWriter*        sinkWriter_  = nullptr;
    unsigned long         streamIdx_   = 0;
    std::vector<u8>       scratchBgra_;

    // Streaming O(1)-RAM uncompressed AVI fallback state
    std::ofstream         aviFile_;
    u64                   aviRiffSizePos_ = 0;
    u64                   aviTotalFramesPos1_ = 0;
    u64                   aviTotalFramesPos2_ = 0;
    u64                   aviMoviSizePos_ = 0;
    u64                   aviMoviBytes_   = 0;
    std::vector<u8>       aviRowBgr_;
};

} // namespace frame::render
