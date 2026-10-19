// Premiere's packed VUYA 8-bit -> planar yuv420p, without swscale.
#pragma once

#include "util.h"

namespace rk {

// Luma is copied; chroma is downsampled 2:1 both ways with the filter swscale uses for
// this conversion by default (bicubic, Keys a = -0.6, stretched to 8 taps, chroma centred
// between the pixel pairs, edges replicated), so the result is within 1 code value of
// FFmpeg's `scale` with the same matrix in and out. No matrix or range change: callers
// use it only when the encoder's matrix and range match the host's.
// src: AV_PIX_FMT_VUYA; dst: allocated AV_PIX_FMT_YUV420P of the same, even, size of at
// least kVuya420MinSize both ways (swscale treats tinier frames' edges differently).
// threads: bands converted in parallel (<= 1: on the calling thread only).
constexpr int kVuya420MinSize = 64;
void vuya_to_yuv420p(const AVFrame* src, AVFrame* dst, int threads);

}  // namespace rk
