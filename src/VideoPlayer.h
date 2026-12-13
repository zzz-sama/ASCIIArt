#pragma once

#include "Common.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

struct VideoInfo {
    int width = 0;
    int height = 0;
    double fps = 0.0;
    double duration = 0.0;  // seconds; 0 when unknown
};

// Decodes video frames with the Windows Media Foundation Source Reader.
// Audio is handled separately by AudioPlayer.
class VideoPlayer {
public:
    VideoPlayer() = default;
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    bool Open(const std::wstring& path, std::wstring& error);
    void Close();

    // Requests a smaller RGBA output frame. When the decoder/video processor
    // can scale, the frame is reduced before it crosses into system memory, so
    // the full-resolution copy never happens. Otherwise the decoded frame is
    // downsampled in software.
    // 0,0 restores full-resolution output.
    void SetTargetSize(int width, int height);

    // Reads the next decoded sample without converting it to RGBA, so frames
    // the player will skip never pay for the conversion.
    bool ReadFrame(double& timestampSeconds, bool& eof, std::wstring& error);

    // Converts the sample returned by ReadFrame into an RGBA image.
    bool DecodeFrame(RgbaImage& image, std::wstring& error);

    // Releases the pending sample without converting it.
    void DiscardFrame();

    // Jumps to a position (seconds from the start). Media Foundation seeks to
    // the nearest keyframe before the target; the prefetcher skips the frames
    // that come earlier so playback resumes at the requested position.
    bool Seek(double seconds, std::wstring& error);

    bool Rewind(std::wstring& error);

    const VideoInfo& Info() const { return info_; }

private:
    enum class PixelFormat { Rgb32, Rgb24, Nv12 };

    bool UpdateCurrentMediaType(std::wstring& error);
    bool ConfigureScaledOutput(int width);
    bool TryScaledOutputType(int width, int height);
    bool CopySampleToImage(IMFSample* sample, RgbaImage& image,
                           std::wstring& error);
    bool CopyPacked(const BYTE* data, LONG pitch, std::size_t length,
                    RgbaImage& image, std::wstring& error);
    bool CopyNv12(const BYTE* data, LONG pitch, std::size_t length,
                  RgbaImage& image, std::wstring& error);

    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;
    Microsoft::WRL::ComPtr<IMFSample> pendingSample_;
    VideoInfo info_{};
    GUID outputSubtype_ = MFVideoFormat_RGB32;
    PixelFormat pixelFormat_ = PixelFormat::Rgb32;
    int bytesPerPixel_ = 4;
    bool hdColor_ = true;
    bool decoderScaled_ = false;
    int frameWidth_ = 0;   // size of the frame the decoder currently outputs
    int frameHeight_ = 0;
    int targetWidth_ = 0;
    int targetHeight_ = 0;
};

// Decodes ahead on a worker thread so decoding overlaps with pacing, tone
// mapping and console output. The Source Reader is created and used only on
// that thread; the caller receives display-ready frames in playback order.
class VideoPrefetcher {
public:
    struct Frame {
        RgbaImage image;
        double pts = 0.0;
    };

    VideoPrefetcher() = default;
    ~VideoPrefetcher();
    VideoPrefetcher(const VideoPrefetcher&) = delete;
    VideoPrefetcher& operator=(const VideoPrefetcher&) = delete;

    // Opens the file on the worker thread and waits for its metadata.
    bool Open(const std::wstring& path, std::wstring& error);

    // Sets the decode size, the frame interval and how many decoded frames may
    // be buffered ahead of playback. 0 removes the limit: frames are buffered
    // until the video ends or memory runs out.
    void Configure(int targetWidth, int targetHeight, double interval,
                   bool loop, std::size_t queueCapacity);

    // Requests a new decode size. Zooming the terminal changes the character
    // grid; the worker applies the new size before the next frame so the
    // picture is not upscaled from stale smaller frames.
    void SetTargetSize(int width, int height);

    // Drops the buffered frames and restarts decoding at position (seconds,
    // relative to the start of the video) with the new decode size. Used when
    // zooming changes the character grid: the current picture keeps playing
    // at the new resolution instead of either jumping ahead or staying blocky.
    // If decoding already reached the end, the worker is restarted from the
    // position so the new size still applies.
    void RestartAt(double position, int width, int height);

    // Waits up to timeoutMs for the next frame. Returns false on timeout or
    // when production stopped; `ended` distinguishes the two.
    bool TryPop(Frame& frame, bool& ended, std::wstring& error, int timeoutMs);

    void Stop();

    const VideoInfo& Info() const { return info_; }

private:
    void Run(std::wstring path);

    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable space_;
    std::deque<Frame> queue_;
    std::thread worker_;
    std::wstring path_;
    VideoInfo info_{};
    std::wstring openError_;
    std::wstring error_;
    int targetWidth_ = 0;
    int targetHeight_ = 0;
    int requestedWidth_ = 0;
    int requestedHeight_ = 0;
    bool resizeRequested_ = false;
    bool seekRequested_ = false;
    double seekSeconds_ = 0.0;
    double skipUntilPts_ = -1.0;  // worker-only: drop frames before a seek target
    std::size_t capacity_ = 4;
    double interval_ = 1.0 / 24.0;
    bool loop_ = false;
    bool opened_ = false;
    bool configured_ = false;
    bool stop_ = false;
    bool ended_ = false;
};
