// VideoFramePool: host frames copied into recycled buffers must match fresh ones exactly.
#include "frames.h"
#include "helpers.h"

#include <doctest/doctest.h>

#include <cstdlib>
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

TEST_CASE("VUYA float host frames: limited-range 16-bit planes, values past white survive") {
    REQUIRE(th::ctx());
    // V, U, Y, A: black, white, a super-white, and an out-of-range value that must clamp.
    const float px[4][4] = {{0, 0, 0, 1}, {0, 0, 1, 1}, {0.1f, -0.2f, 1.05f, 0.5f}, {0.6f, -0.7f, -0.2f, 2}};
    const int want[4][4] = {  // Y, U, V, A
        {16 * 256, 128 * 256, 128 * 256, 65535},
        {235 * 256, 128 * 256, 128 * 256, 65535},
        {(int)((16 + 219 * 1.05f) * 256 + 0.5f), (int)((128 - 224 * 0.2f) * 256 + 0.5f), (int)((128 + 224 * 0.1f) * 256 + 0.5f), 32768},
        {0, 0, 65535, 65535}};
    // 19 pixels: two 8-pixel SIMD steps and a scalar tail must agree.
    const int w = 19;
    std::vector<float> row(4 * w);
    for (int x = 0; x < w; ++x) memcpy(&row[4 * x], px[x % 4], sizeof px[0]);
    rk_stream_info info{};
    info.width = w;
    info.height = 1;
    info.pixel_format = RK_PIX_VUYA32F;
    rk_video_frame f{};
    f.struct_size = sizeof f;
    f.planes[0] = reinterpret_cast<const uint8_t*>(row.data());
    f.strides[0] = (int32_t)(row.size() * sizeof(float));
    std::string err;
    VideoFramePool pool;
    FramePtr out = import_video_frame(info, f, err, &pool);
    REQUIRE_MESSAGE(out, err);
    CHECK(out->format == AV_PIX_FMT_YUVA444P16LE);
    for (int x = 0; x < w; ++x)
        for (int p = 0; p < 4; ++p) {
            CAPTURE(x);
            CAPTURE(p);
            const int got = reinterpret_cast<const uint16_t*>(out->data[p])[x];
            CHECK(std::abs(got - want[x % 4][p]) <= 1);
        }
}

TEST_CASE("BGRA float32 host frames: SSE transpose matches scalar for both 4-plane alpha and 3-plane opaque") {
    REQUIRE(th::ctx());
    // 19 pixels across 2 rows: 4-pixel SIMD steps + 3-pixel scalar tail, checking G,B,R[,A] plane order.
    const float px[4][4] = {{0.1f, 0.2f, 0.3f, 0.4f}, {1.25f, -0.1f, 0.5f, 1.0f}, {0.0f, 0.75f, 0.25f, 0.0f}, {0.9f, 0.8f, 0.7f, 0.6f}};
    const int w = 19, h = 2;
    std::vector<float> buf(4 * w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) memcpy(&buf[4 * (y * w + x)], px[(x + y) % 4], sizeof px[0]);
    rk_stream_info info{};
    info.width = w;
    info.height = h;
    info.pixel_format = RK_PIX_BGRA32F;
    rk_video_frame f{};
    f.struct_size = sizeof f;
    f.planes[0] = reinterpret_cast<const uint8_t*>(buf.data());
    f.strides[0] = (int32_t)(w * 4 * sizeof(float));

    std::string err;
    VideoFramePool pool;
    FramePtr with_a = import_video_frame(info, f, err, &pool, true);
    REQUIRE_MESSAGE(with_a, err);
    CHECK(with_a->format == AV_PIX_FMT_GBRAPF32LE);

    VideoFramePool pool3;
    FramePtr no_a = import_video_frame(info, f, err, &pool3, false);
    REQUIRE_MESSAGE(no_a, err);
    CHECK(no_a->format == AV_PIX_FMT_GBRPF32LE);
    CHECK(no_a->data[3] == nullptr);

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float* src = px[(x + y) % 4];  // packed B,G,R,A
            const float want[4] = {src[1], src[0], src[2], src[3]};  // planar G,B,R,A
            for (int p = 0; p < 4; ++p)
                CHECK(reinterpret_cast<const float*>(with_a->data[p] + (ptrdiff_t)y * with_a->linesize[p])[x] == want[p]);
            for (int p = 0; p < 3; ++p)
                CHECK(reinterpret_cast<const float*>(no_a->data[p] + (ptrdiff_t)y * no_a->linesize[p])[x] == want[p]);
        }
}

