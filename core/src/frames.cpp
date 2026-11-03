#include "frames.h"

#include <algorithm>
#include <cstring>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace rk {

AVPixelFormat host_av_format(rk_pixel_format f) {
    switch (f) {
        case RK_PIX_BGRA8: return AV_PIX_FMT_BGRA;
        case RK_PIX_BGRA16: return AV_PIX_FMT_BGRA64LE;
        case RK_PIX_BGRA32F: return AV_PIX_FMT_GBRAPF32LE;
        case RK_PIX_VUYA8: return AV_PIX_FMT_VUYA;
        case RK_PIX_YUV420P8: return AV_PIX_FMT_YUV420P;
        case RK_PIX_YUV420P10: return AV_PIX_FMT_YUV420P10LE;
        case RK_PIX_P010: return AV_PIX_FMT_P010LE;
        case RK_PIX_VUYA32F: break;
    }
    return AV_PIX_FMT_NONE;
}

bool host_format_has_alpha(rk_pixel_format f) {
    return f == RK_PIX_BGRA8 || f == RK_PIX_BGRA16 || f == RK_PIX_BGRA32F || f == RK_PIX_VUYA8;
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

FramePtr import_video_frame(const rk_stream_info& info, const rk_video_frame& in, std::string& err, VideoFramePool* pool) {
    AVPixelFormat pf = host_av_format(info.pixel_format);
    if (pf == AV_PIX_FMT_NONE) {
        err = "unsupported host pixel format";
        return nullptr;
    }
    FramePtr f = make_frame();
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
                for (int x = 0; x < w * 4; ++x) d[x] = (uint16_t)std::min<uint32_t>(65535u, (uint32_t)s[x] * 2u);
            }
            break;
        case RK_PIX_BGRA32F:  // packed BGRA float -> planar G,B,R,A
            for (int y = 0; y < h; ++y) {
                auto* s = reinterpret_cast<const float*>(row(0, y));
                auto* g = reinterpret_cast<float*>(f->data[0] + (ptrdiff_t)y * f->linesize[0]);
                auto* b = reinterpret_cast<float*>(f->data[1] + (ptrdiff_t)y * f->linesize[1]);
                auto* r = reinterpret_cast<float*>(f->data[2] + (ptrdiff_t)y * f->linesize[2]);
                auto* a = reinterpret_cast<float*>(f->data[3] + (ptrdiff_t)y * f->linesize[3]);
                for (int x = 0; x < w; ++x) {
                    b[x] = s[4 * x + 0];
                    g[x] = s[4 * x + 1];
                    r[x] = s[4 * x + 2];
                    a[x] = s[4 * x + 3];
                }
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
        case RK_PIX_VUYA32F:
            err = "VUYA 32f input is not supported yet";
            return nullptr;
    }
    f->pts = in.pts;
    f->sample_aspect_ratio = {info.par_num > 0 ? info.par_num : 1, info.par_den > 0 ? info.par_den : 1};
    return f;
}

FramePtr import_audio_frame(const AVChannelLayout& layout, int sample_rate, const float* const* planes, int planar,
                            int nb_samples, int64_t pts) {
    FramePtr f = make_frame();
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
