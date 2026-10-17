// Host frame/sample buffers -> AVFrame.
#pragma once

#include "util.h"

#include <reflekt/reflekt.h>

#include <string>

namespace rk {

// FFmpeg pixel format the core uses internally for a host format
// (AV_PIX_FMT_NONE when unsupported).
AVPixelFormat host_av_format(rk_pixel_format f);
bool host_format_has_alpha(rk_pixel_format f);
int host_format_depth(rk_pixel_format f);

// Copies one host frame into a newly allocated AVFrame (handles bottom-up
// strides and Premiere's 16-bit 0..32768 scale). Returns nullptr + err on failure.
FramePtr import_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err);

// Copies planar float samples into a new fltp AVFrame.
FramePtr import_audio_frame(const AVChannelLayout& layout, int sample_rate, const float* const* planes,
                            int planar, int nb_samples, int64_t pts);

}  // namespace rk
