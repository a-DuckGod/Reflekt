// VideoFramePool: host frames copied into recycled buffers must match fresh ones exactly.
#include "frames.h"
#include "helpers.h"

#include <doctest/doctest.h>

#include <cstring>
#include <vector>

extern "C" {
#include <libavutil/pixdesc.h>
}

using namespace rk;

namespace {

// A host yuv420p frame with padded, bottom-up luma rows and a distinct value per byte.
struct HostPlanes {
    std::vector<uint8_t> y, u, v;
    rk_video_frame f{};
    HostPlanes(int w, int h, int seed) {
        const int cw = (w + 1) / 2, ch = (h + 1) / 2, yrb = w + 40, crb = cw + 24;
        y.resize((size_t)yrb * h);
        u.resize((size_t)crb * ch);
        v.resize((size_t)crb * ch);
        for (size_t i = 0; i < y.size(); ++i) y[i] = (uint8_t)(i * 7 + seed);
        for (size_t i = 0; i < u.size(); ++i) u[i] = (uint8_t)(i * 3 + seed);
        for (size_t i = 0; i < v.size(); ++i) v[i] = (uint8_t)(i * 5 + seed);
        f.struct_size = sizeof f;
        f.planes[0] = y.data() + (size_t)(h - 1) * yrb;  // bottom-up
        f.strides[0] = -yrb;
        f.planes[1] = u.data();
        f.strides[1] = crb;
        f.planes[2] = v.data();
        f.strides[2] = crb;
    }
};

bool same_pixels(const AVFrame* a, const AVFrame* b) {
    if (a->format != b->format || a->width != b->width || a->height != b->height) return false;
    const auto* d = av_pix_fmt_desc_get((AVPixelFormat)a->format);
    for (int p = 0; p < 3; ++p) {
        const int ph = p == 0 ? a->height : AV_CEIL_RSHIFT(a->height, d->log2_chroma_h);
        const int pw = p == 0 ? a->width : AV_CEIL_RSHIFT(a->width, d->log2_chroma_w);
        for (int r = 0; r < ph; ++r)
            if (memcmp(a->data[p] + (ptrdiff_t)r * a->linesize[p], b->data[p] + (ptrdiff_t)r * b->linesize[p], pw) != 0) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("pooled host frames equal freshly allocated ones, and buffers are reused") {
    REQUIRE(th::ctx());  // loads FFmpeg
    for (auto [w, h] : {std::pair{1920, 1080}, std::pair{641, 361}, std::pair{2, 2}}) {
        CAPTURE(w);
        CAPTURE(h);
        rk_stream_info info{};
        info.width = w;
        info.height = h;
        info.pixel_format = RK_PIX_YUV420P8;
        VideoFramePool pool;
        const uint8_t* first_buffer = nullptr;
        for (int i = 0; i < 4; ++i) {
            HostPlanes host(w, h, i);
            std::string err;
            FramePtr fresh = import_video_frame(info, host.f, err);
            FramePtr pooled = import_video_frame(info, host.f, err, &pool);
            REQUIRE(fresh);
            REQUIRE(pooled);
            CHECK(same_pixels(fresh.get(), pooled.get()));
            for (int p = 0; p < 3; ++p) CHECK(pooled->linesize[p] % 32 == 0);
            if (i == 0) first_buffer = pooled->buf[0]->data;
            else CHECK(pooled->buf[0]->data == first_buffer);  // the previous frame went back to the pool
        }
    }
}

TEST_CASE("frame pool follows a size change; its frames outlive it") {
    REQUIRE(th::ctx());
    FramePtr kept;
    {
        VideoFramePool pool;
        for (auto [w, h] : {std::pair{64, 64}, std::pair{128, 32}}) {
            FramePtr f = make_frame();
            f->format = AV_PIX_FMT_YUV420P;
            f->width = w;
            f->height = h;
            REQUIRE(pool.get_buffer(f.get()));
            CHECK(f->buf[0]->size >= w * h * 3 / 2);
            memset(f->data[0], 1, (size_t)f->linesize[0] * h);
            kept = std::move(f);
        }
        FramePtr has_buffer = make_frame();
        has_buffer->format = AV_PIX_FMT_YUV420P;
        has_buffer->width = has_buffer->height = 16;
        REQUIRE(av_frame_get_buffer(has_buffer.get(), 0) >= 0);
        CHECK_FALSE(pool.get_buffer(has_buffer.get()));
    }
    // The pool is gone; the frame it handed out is still valid (freed with its last reference).
    CHECK(kept->data[0][0] == 1);
    kept.reset();
}
