// RK_FRAME_SHARED_LAYOUT: frames reflekt-encoder.exe hands the core in its own layout must be,
// pixel for pixel, the frames the core makes from the host's original, and a frame kept by
// reference must be released exactly once, when the core is done with it.
#include "frames.h"
#include "helpers.h"

#include <reflekt/vuya32f.h>

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <vector>

extern "C" {
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

using namespace rk;

namespace {

bool same_planes(const AVFrame* a, const AVFrame* b) {
    if (a->format != b->format || a->width != b->width || a->height != b->height) return false;
    const auto* d = av_pix_fmt_desc_get((AVPixelFormat)a->format);
    for (int p = 0; p < av_pix_fmt_count_planes((AVPixelFormat)a->format); ++p) {
        const int ph = p == 0 || p == 3 ? a->height : AV_CEIL_RSHIFT(a->height, d->log2_chroma_h);
        const int bytes = av_image_get_linesize((AVPixelFormat)a->format, a->width, p);
        for (int r = 0; r < ph; ++r)
            if (memcmp(a->data[p] + (ptrdiff_t)r * a->linesize[p], b->data[p] + (ptrdiff_t)r * b->linesize[p], bytes) != 0) return false;
    }
    return true;
}

int released = 0;
void RK_CALL count_release(void*, const rk_video_frame*) { ++released; }

}  // namespace

TEST_CASE("VUYA32F converted by the host into the shared layout equals the core's own import") {
    REQUIRE(th::ctx());  // loads FFmpeg
    for (auto [w, h] : {std::pair{1920, 1080}, std::pair{641, 361}, std::pair{3, 2}}) {
        CAPTURE(w);
        CAPTURE(h);
        rk_stream_info info{};
        info.struct_size = sizeof info;
        info.width = w;
        info.height = h;
        info.pixel_format = RK_PIX_VUYA32F;
        // Premiere's float VUYA, with super-whites, out-of-range chroma, NaN-free odd values.
        std::vector<float> host((size_t)w * h * 4);
        for (size_t i = 0; i < host.size(); ++i) {
            const float t = std::sin((float)i * 0.37f) * 0.7f;
            host[i] = (i % 4 == 2) ? 0.5f + t * 0.8f : (i % 4 == 3) ? 0.5f + t * 0.7f : t;  // Y may pass 1.0, U/V pass +-0.5
        }
        rk_video_frame in{};
        in.struct_size = sizeof in;
        in.planes[0] = reinterpret_cast<const uint8_t*>(host.data());
        in.strides[0] = w * 16;
        std::string err;
        FramePtr core = import_video_frame(info, in, err);
        REQUIRE(core);

        // What rkipc::FrameSender writes into a slot: 16-bit planes, rows of 64-byte multiples.
        const int stride = (w * 2 + 63) / 64 * 64;
        std::vector<uint16_t> slot((size_t)stride / 2 * h * 4);
        rk_video_frame shared{};
        shared.struct_size = sizeof shared;
        for (int p = 0; p < 4; ++p) {
            shared.planes[p] = reinterpret_cast<const uint8_t*>(slot.data() + (size_t)p * stride / 2 * h);
            shared.strides[p] = stride;
        }
        auto row = [&](int p, int y) { return const_cast<uint16_t*>(reinterpret_cast<const uint16_t*>(shared.planes[p] + (size_t)y * stride)); };
        for (int y = 0; y < h; ++y) rkpix::vuya32f_row(host.data() + (size_t)y * w * 4, row(0, y), row(1, y), row(2, y), row(3, y), w);

        SUBCASE("kept by reference: read in place, released once when the last reference goes") {
            released = 0;
            shared.flags = RK_FRAME_KEEP_REFERENCE | RK_FRAME_SHARED_LAYOUT;
            shared.release = count_release;
            FramePtr f = wrap_shared_video_frame(info, shared, err);
            REQUIRE(f);
            CHECK(f->data[0] == shared.planes[0]);
            CHECK(same_planes(f.get(), core.get()));
            FramePtr clone(av_frame_clone(f.get()));
            f.reset();
            CHECK(released == 0);
            clone.reset();
            CHECK(released == 1);
        }
        SUBCASE("without a reference: copied") {
            VideoFramePool pool;
            shared.flags = RK_FRAME_SHARED_LAYOUT;
            FramePtr f = wrap_shared_video_frame(info, shared, err, &pool);
            REQUIRE(f);
            CHECK(f->data[0] != shared.planes[0]);
            CHECK(same_planes(f.get(), core.get()));
        }
    }
}

TEST_CASE("a shared-layout frame the core refuses is still released") {
    REQUIRE(th::ctx());
    rk_stream_info info{};
    info.struct_size = sizeof info;
    info.width = 64;
    info.height = 64;
    info.pixel_format = RK_PIX_BGRA8;  // no shared layout for packed RGB
    std::vector<uint8_t> px(64 * 64 * 4);
    rk_video_frame f{};
    f.struct_size = sizeof f;
    f.planes[0] = px.data();
    f.strides[0] = 64 * 4;
    f.flags = RK_FRAME_KEEP_REFERENCE | RK_FRAME_SHARED_LAYOUT;
    f.release = count_release;
    released = 0;
    std::string err;
    CHECK_FALSE(wrap_shared_video_frame(info, f, err));
    CHECK(released == 1);
}
