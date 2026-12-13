// Host frame/sample buffers -> AVFrame.
#pragma once

#include "util.h"

#include <reflekt/reflekt.h>

#include <string>

namespace rk {

// FFmpeg pixel format the core uses internally for a host format
// (AV_PIX_FMT_NONE when unsupported).
AVPixelFormat host_av_format(rk_pixel_format f, bool keep_alpha = true);
bool host_format_has_alpha(rk_pixel_format f);
int host_format_depth(rk_pixel_format f);

// Recycles the buffers of same-sized video frames. A fresh 1080p buffer per frame cost
// ~0.4 ms of page faults and zeroing on Windows before any pixel was copied, on the
// host's thread. get_buffer() must be called from one thread at a time; its frames may be
// released on any thread and may outlive the pool (it is freed with the last one).
class VideoFramePool {
public:
    VideoFramePool() = default;
    VideoFramePool(const VideoFramePool&) = delete;
    VideoFramePool& operator=(const VideoFramePool&) = delete;
    ~VideoFramePool();
    // Gives f (format, width and height set) a buffer; false when out of memory.
    bool get_buffer(AVFrame* f);

private:
    AVBufferPool* pool_ = nullptr;
    int format_ = -1, width_ = 0, height_ = 0;
};

// Copies one host frame into a new AVFrame (handles bottom-up strides and Premiere's
// 16-bit 0..32768 scale), from `pool` when given. Returns nullptr + err on failure.
// clamp_float holds float RGB (RK_PIX_BGRA32F) colour to 0..1 on the way in.
FramePtr import_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err,
                            VideoFramePool* pool = nullptr, bool keep_alpha = true, bool clamp_float = false);

// A frame whose planes are already in the core's own layout (RK_FRAME_SHARED_LAYOUT). With
// RK_FRAME_KEEP_REFERENCE and a release callback the AVFrame points at the host's planes and
// calls release when its last reference goes; otherwise the planes are copied (from `pool`)
// and release, if any, is called before returning. release is called on every path.
FramePtr wrap_shared_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err, VideoFramePool* pool = nullptr);

// Copies planar float samples into a new fltp AVFrame.
FramePtr import_audio_frame(const AVChannelLayout& layout, int sample_rate, const float* const* planes,
                            int planar, int nb_samples, int64_t pts);

}  // namespace rk
