// Deterministic synthetic sources for tests and Scene Test.
#pragma once

#include <reflekt/reflekt.h>

#include <cstdint>
#include <vector>

namespace synth {

struct VideoBuffer {
    std::vector<uint8_t> planes[3];
    int32_t strides[3] = {};
    // cache of the static background
    std::vector<uint8_t> background[3];
    int w = 0, h = 0;
    rk_pixel_format fmt = RK_PIX_BGRA8;
};

// Fills `buf` with frame `n` of a moving test pattern in the given host format.
void make_video_frame(const rk_stream_info& info, int64_t n, VideoBuffer& buf, rk_video_frame& out);

// One block of `count` samples per channel, sine at 220*(ch+1) Hz (channel ident).
void make_audio(int channels, int sample_rate, int64_t first_sample, int count, std::vector<std::vector<float>>& planes);

}  // namespace synth
