#include "frames.h"

#include <reflekt/vuya32f.h>

#include <smmintrin.h>  // SSE4.1

#include <algorithm>
#include <cstring>
#include <new>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace rk {

namespace {

// Unpack BGRA float32 pixels into planar G, B, R (and optionally A) via SSE transpose.
// Clamp: B, G and R are held to 0..1 (NaN becomes 0), alpha is left alone.
template <bool WithAlpha, bool Clamp>
void bgra32f_row(const float* s, float* g, float* b, float* r, float* a, int w) {
    const __m128 lo = _mm_setzero_ps(), hi = _mm_set1_ps(1.0f);
    int x = 0;
    for (; x + 4 <= w; x += 4) {
        __m128 p0 = _mm_loadu_ps(s + 4 * x);
        __m128 p1 = _mm_loadu_ps(s + 4 * x + 4);
        __m128 p2 = _mm_loadu_ps(s + 4 * x + 8);
        __m128 p3 = _mm_loadu_ps(s + 4 * x + 12);
        _MM_TRANSPOSE4_PS(p0, p1, p2, p3);  // p0=B, p1=G, p2=R, p3=A
        if constexpr (Clamp) {  // max(p, 0) first: it returns 0 for NaN
            p0 = _mm_min_ps(_mm_max_ps(p0, lo), hi);
            p1 = _mm_min_ps(_mm_max_ps(p1, lo), hi);
            p2 = _mm_min_ps(_mm_max_ps(p2, lo), hi);
        }
        _mm_storeu_ps(g + x, p1);
        _mm_storeu_ps(b + x, p0);
        _mm_storeu_ps(r + x, p2);
        if constexpr (WithAlpha) _mm_storeu_ps(a + x, p3);
    }
    for (; x < w; ++x) {
        auto c = [](float v) { return Clamp ? (v > 0.0f ? std::min(v, 1.0f) : 0.0f) : v; };  // NaN -> 0
        b[x] = c(s[4 * x + 0]);
        g[x] = c(s[4 * x + 1]);
        r[x] = c(s[4 * x + 2]);
        if constexpr (WithAlpha) a[x] = s[4 * x + 3];
    }
}

}  // namespace

AVPixelFormat host_av_format(rk_pixel_format f, bool keep_alpha) {
    switch (f) {
        case RK_PIX_BGRA8: return AV_PIX_FMT_BGRA;
        case RK_PIX_BGRA16: return AV_PIX_FMT_BGRA64LE;
        case RK_PIX_BGRA32F: return keep_alpha ? AV_PIX_FMT_GBRAPF32LE : AV_PIX_FMT_GBRPF32LE;
        case RK_PIX_VUYA8: return AV_PIX_FMT_VUYA;
        case RK_PIX_YUV420P8: return AV_PIX_FMT_YUV420P;
        case RK_PIX_YUV420P10: return AV_PIX_FMT_YUV420P10LE;
        case RK_PIX_P010: return AV_PIX_FMT_P010LE;
        case RK_PIX_VUYA32F: return AV_PIX_FMT_YUVA444P16LE;
    }
    return AV_PIX_FMT_NONE;
}

bool host_format_has_alpha(rk_pixel_format f) {
    return f == RK_PIX_BGRA8 || f == RK_PIX_BGRA16 || f == RK_PIX_BGRA32F || f == RK_PIX_VUYA8 || f == RK_PIX_VUYA32F;
}

int host_format_depth(rk_pixel_format f) {
    switch (f) {
        case RK_PIX_BGRA16: return 16;
        case RK_PIX_BGRA32F: case RK_PIX_VUYA32F: return 32;
        case RK_PIX_YUV420P10: case RK_PIX_P010: return 10;
        default: return 8;
    }
}

VideoFramePool::~VideoFramePool() { av_buffer_pool_uninit(&pool_); }

bool VideoFramePool::get_buffer(AVFrame* f) {
    constexpr int kAlign = 64;
    uint8_t* data[4] = {};
    int linesize[4] = {};
    // Size and line layout for this format, with rows aligned for SIMD.
    const int size = av_image_fill_arrays(data, linesize, nullptr, (AVPixelFormat)f->format, f->width, f->height, kAlign);
    if (size < 0) return false;
    if (!pool_ || f->format != format_ || f->width != width_ || f->height != height_) {
        av_buffer_pool_uninit(&pool_);
        pool_ = av_buffer_pool_init((size_t)size + kAlign, nullptr);
        if (!pool_) return false;
        format_ = f->format;
        width_ = f->width;
        height_ = f->height;
    }
    if (f->buf[0]) return false;  // only for frames without a buffer yet
    AVBufferRef* buf = av_buffer_pool_get(pool_);
    if (!buf) return false;
    f->buf[0] = buf;
    av_image_fill_arrays(f->data, f->linesize, buf->data, (AVPixelFormat)format_, width_, height_, kAlign);
    f->extended_data = f->data;
    return true;
}

FramePtr import_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err, VideoFramePool* pool, bool keep_alpha,
                            bool clamp_float) {
    AVPixelFormat pf = host_av_format(info.pixel_format, keep_alpha);
    if (pf == AV_PIX_FMT_NONE) {
        err = "unsupported host pixel format";
        return nullptr;
    }
    if (!in.planes[0]) {  // the packed formats below read plane 0 without looking
        err = "missing plane 0";
        return nullptr;
    }
    FramePtr f = make_frame();
    if (!f) {
        err = "out of memory allocating frame";
        return nullptr;
    }
    f->format = pf;
    f->width = info.width;
    f->height = info.height;
    if (pool) {
        if (!pool->get_buffer(f.get())) {
            err = "out of memory allocating frame";
            return nullptr;
        }
    } else if (int r = av_frame_get_buffer(f.get(), 0); r < 0) {
        err = "out of memory allocating frame: " + av_err(r);
        return nullptr;
    }
    const int w = info.width, h = info.height;

    auto row = [&](int plane, int y) { return in.planes[plane] + (ptrdiff_t)y * in.strides[plane]; };

    switch (info.pixel_format) {
        case RK_PIX_BGRA8:
        case RK_PIX_VUYA8:
            for (int y = 0; y < h; ++y) memcpy(f->data[0] + (ptrdiff_t)y * f->linesize[0], row(0, y), (size_t)w * 4);
            break;
        case RK_PIX_BGRA16:  // Premiere 16u uses 0..32768; FFmpeg expects 0..65535
            for (int y = 0; y < h; ++y) {
                auto* s = reinterpret_cast<const uint16_t*>(row(0, y));
                auto* d = reinterpret_cast<uint16_t*>(f->data[0] + (ptrdiff_t)y * f->linesize[0]);
                // Doubled with saturation (x + x, clamped at 65535), 8 values per step: the
                // scalar loop took 7 ms per 1080p frame on the host's push thread.
                int x = 0;
                for (; x + 8 <= w * 4; x += 8) {
                    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(d + x), _mm_adds_epu16(v, v));
                }
                for (; x < w * 4; ++x) d[x] = (uint16_t)std::min<uint32_t>(65535u, (uint32_t)s[x] * 2u);
            }
            break;
        case RK_PIX_BGRA32F:  // packed BGRA float -> planar G,B,R[,A]
            for (int y = 0; y < h; ++y) {
                auto* s = reinterpret_cast<const float*>(row(0, y));
                auto* g = reinterpret_cast<float*>(f->data[0] + (ptrdiff_t)y * f->linesize[0]);
                auto* b = reinterpret_cast<float*>(f->data[1] + (ptrdiff_t)y * f->linesize[1]);
                auto* r = reinterpret_cast<float*>(f->data[2] + (ptrdiff_t)y * f->linesize[2]);
                auto* a = f->data[3] ? reinterpret_cast<float*>(f->data[3] + (ptrdiff_t)y * f->linesize[3]) : nullptr;
                if (a && clamp_float) bgra32f_row<true, true>(s, g, b, r, a, w);
                else if (a) bgra32f_row<true, false>(s, g, b, r, a, w);
                else if (clamp_float) bgra32f_row<false, true>(s, g, b, r, nullptr, w);
                else bgra32f_row<false, false>(s, g, b, r, nullptr, w);
            }
            break;
        case RK_PIX_YUV420P8:
        case RK_PIX_YUV420P10:
        case RK_PIX_P010: {
            auto* d = av_pix_fmt_desc_get(pf);
            for (int p = 0; p < d->nb_components && p < 4 && f->data[p]; ++p) {
                int plane_h = p == 0 ? h : AV_CEIL_RSHIFT(h, d->log2_chroma_h);
                int bytes = av_image_get_linesize(pf, w, p);
                if (!in.planes[p]) {
                    err = "missing plane " + std::to_string(p);
                    return nullptr;
                }
                // One thread: the copy is memory-bound (~0.35 ms per 1080p frame), and starting
                // helper threads per frame made it 1.0-1.8 ms.
                for (int y = 0; y < plane_h; ++y) memcpy(f->data[p] + (ptrdiff_t)y * f->linesize[p], row(p, y), (size_t)bytes);
            }
            break;
        }
        case RK_PIX_VUYA32F:  // packed float V,U,Y,A (Y 0..1, U/V -0.5..0.5) -> 16-bit limited-range planes
            // Values outside 0..1 (super-whites, out-of-gamut colour) keep as much as 16-bit
            // limited range holds (Y up to ~1.09) instead of clipping at white.
            // One thread: in Premiere the read runs at ~3.5 GB/s however many threads share it
            // (round 10: 3 threads, same 9 ms per 1080p frame, 25% more CPU).
            for (int y = 0; y < h; ++y) {
                auto* s = reinterpret_cast<const float*>(row(0, y));
                auto* yy = reinterpret_cast<uint16_t*>(f->data[0] + (ptrdiff_t)y * f->linesize[0]);
                auto* u = reinterpret_cast<uint16_t*>(f->data[1] + (ptrdiff_t)y * f->linesize[1]);
                auto* v = reinterpret_cast<uint16_t*>(f->data[2] + (ptrdiff_t)y * f->linesize[2]);
                auto* a = reinterpret_cast<uint16_t*>(f->data[3] + (ptrdiff_t)y * f->linesize[3]);
                rkpix::vuya32f_row(s, yy, u, v, a, w);
            }
            break;
    }
    f->pts = in.pts;
    f->sample_aspect_ratio = {info.par_num > 0 ? info.par_num : 1, info.par_den > 0 ? info.par_den : 1};
    return f;
}

namespace {

void free_shared_frame(void* opaque, uint8_t*) {
    auto* held = static_cast<rk_video_frame*>(opaque);
    held->release(held->release_user, held);
    delete held;
}

}  // namespace

FramePtr wrap_shared_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err, VideoFramePool* pool) {
    const bool keep = (in.flags & RK_FRAME_KEEP_REFERENCE) && in.release;
    auto release = [&] {
        if (keep) in.release(in.release_user, &in);
    };
    AVPixelFormat pf = AV_PIX_FMT_NONE;
    switch (info.pixel_format) {
        case RK_PIX_VUYA32F: case RK_PIX_YUV420P8: case RK_PIX_YUV420P10: case RK_PIX_P010: pf = host_av_format(info.pixel_format); break;
        default: break;
    }
    if (pf == AV_PIX_FMT_NONE) {
        release();
        err = "this pixel format has no shared layout";
        return nullptr;
    }
    const int w = info.width, h = info.height, planes = av_pix_fmt_count_planes(pf);
    for (int p = 0; p < planes; ++p) {
        if (!in.planes[p] || in.strides[p] < av_image_get_linesize(pf, w, p)) {
            release();
            err = "missing plane " + std::to_string(p) + " or stride too small";
            return nullptr;
        }
    }
    FramePtr f = make_frame();
    if (!f) {
        release();
        err = "out of memory allocating frame";
        return nullptr;
    }
    f->format = pf;
    f->width = w;
    f->height = h;
    if (keep) {
        auto* held = new (std::nothrow) rk_video_frame(in);
        f->buf[0] = held ? av_buffer_create(const_cast<uint8_t*>(in.planes[0]), 1, free_shared_frame, held, AV_BUFFER_FLAG_READONLY) : nullptr;
        if (!f->buf[0]) {
            delete held;
            release();
            err = "out of memory allocating frame";
            return nullptr;
        }
        for (int p = 0; p < planes; ++p) {
            f->data[p] = const_cast<uint8_t*>(in.planes[p]);
            f->linesize[p] = in.strides[p];
        }
        f->extended_data = f->data;
    } else {
        if (pool ? !pool->get_buffer(f.get()) : av_frame_get_buffer(f.get(), 0) < 0) {
            err = "out of memory allocating frame";
            return nullptr;
        }
        const auto* d = av_pix_fmt_desc_get(pf);
        for (int p = 0; p < planes; ++p) {
            const int rows = p == 0 || p == 3 ? h : AV_CEIL_RSHIFT(h, d->log2_chroma_h);
            av_image_copy_plane(f->data[p], f->linesize[p], in.planes[p], in.strides[p], av_image_get_linesize(pf, w, p), rows);
        }
    }
    f->pts = in.pts;
    f->sample_aspect_ratio = {info.par_num > 0 ? info.par_num : 1, info.par_den > 0 ? info.par_den : 1};
    return f;
}

FramePtr import_audio_frame(const AVChannelLayout& layout, int sample_rate, const float* const* planes, int planar,
                            int nb_samples, int64_t pts) {
    FramePtr f = make_frame();
    if (!f) return nullptr;
    f->format = AV_SAMPLE_FMT_FLTP;
    f->sample_rate = sample_rate;
    f->nb_samples = nb_samples;
    av_channel_layout_copy(&f->ch_layout, &layout);
    if (av_frame_get_buffer(f.get(), 0) < 0) return nullptr;
    const int ch = layout.nb_channels;
    if (planar) {
        for (int c = 0; c < ch; ++c) memcpy(f->extended_data[c], planes[c], sizeof(float) * nb_samples);
    } else {
        const float* src = planes[0];
        for (int c = 0; c < ch; ++c) {
            auto* d = reinterpret_cast<float*>(f->extended_data[c]);
            for (int i = 0; i < nb_samples; ++i) d[i] = src[i * ch + c];
        }
    }
    f->pts = pts;
    return f;
}

}  // namespace rk
