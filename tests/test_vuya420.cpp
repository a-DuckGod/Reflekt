// The VUYA -> yuv420p fast path against FFmpeg's own `scale` filter (what it replaces).
#include "helpers.h"
#include "vuya420.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#endif
#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <random>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

using namespace rk;

namespace {

FramePtr alloc(AVPixelFormat f, int w, int h) {
    FramePtr fr = make_frame();
    fr->format = f;
    fr->width = w;
    fr->height = h;
    REQUIRE(av_frame_get_buffer(fr.get(), 0) >= 0);
    return fr;
}

// The tail export.cpp builds for a VUYA host frame and a yuv420p encoder (BT.709, tv range).
FramePtr via_scale_filter(const AVFrame* src) {
    GraphPtr g(avfilter_graph_alloc());
    AVFilterContext *in = nullptr, *out = nullptr;
    std::string args = "video_size=" + std::to_string(src->width) + "x" + std::to_string(src->height) +
                       ":pix_fmt=" + std::to_string(AV_PIX_FMT_VUYA) + ":time_base=1/60:colorspace=bt709:range=tv";
    REQUIRE(avfilter_graph_create_filter(&in, avfilter_get_by_name("buffer"), "in", args.c_str(), nullptr, g.get()) >= 0);
    REQUIRE(avfilter_graph_create_filter(&out, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, g.get()) >= 0);
    AVFilterInOut* o = avfilter_inout_alloc();
    AVFilterInOut* i = avfilter_inout_alloc();
    o->name = av_strdup("in");
    o->filter_ctx = in;
    i->name = av_strdup("out");
    i->filter_ctx = out;
    int r = avfilter_graph_parse_ptr(g.get(), "scale=threads=1:in_color_matrix=bt709:out_color_matrix=bt709:out_range=tv,format=pix_fmts=yuv420p",
                                     &i, &o, nullptr);
    avfilter_inout_free(&i);
    avfilter_inout_free(&o);
    REQUIRE(r >= 0);
    REQUIRE(avfilter_graph_config(g.get(), nullptr) >= 0);
    FramePtr copy(av_frame_clone(src));
    copy->colorspace = AVCOL_SPC_BT709;
    copy->color_range = AVCOL_RANGE_MPEG;
    REQUIRE(av_buffersrc_add_frame(in, copy.get()) >= 0);
    FramePtr res = make_frame();
    REQUIRE(av_buffersink_get_frame(out, res.get()) >= 0);
    return res;
}

struct Diff {
    int luma_max = 0, chroma_max = 0;
    double chroma_exact = 0;
};

Diff compare(const AVFrame* a, const AVFrame* b) {
    Diff d;
    long long n = 0, same = 0;
    for (int p = 0; p < 3; ++p) {
        const int w = p ? a->width / 2 : a->width, h = p ? a->height / 2 : a->height;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int e = std::abs(a->data[p][y * a->linesize[p] + x] - b->data[p][y * b->linesize[p] + x]);
                if (!p) {
                    d.luma_max = std::max(d.luma_max, e);
                } else {
                    d.chroma_max = std::max(d.chroma_max, e);
                    ++n;
                    same += e == 0;
                }
            }
    }
    d.chroma_exact = n ? (double)same / n : 1;
    return d;
}

// gradient: smooth ramps (+ a sharp edge); otherwise uniform noise, the worst case for ringing.
FramePtr make_vuya(int w, int h, bool gradient, unsigned seed) {
    FramePtr f = alloc(AV_PIX_FMT_VUYA, w, h);
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> any(0, 255);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = f->data[0] + (ptrdiff_t)y * f->linesize[0] + 4 * x;
            if (gradient) {
                p[0] = (uint8_t)(16 + 224 * x / w);
                p[1] = (uint8_t)(x < w / 3 ? 240 : 16 + 224 * y / h);
                p[2] = (uint8_t)(16 + 219 * (x + y) / (w + h));
            } else {
                p[0] = (uint8_t)any(rng);
                p[1] = (uint8_t)any(rng);
                p[2] = (uint8_t)any(rng);
            }
            p[3] = 255;
        }
    return f;
}

}  // namespace

TEST_CASE("VUYA -> yuv420p fast path matches FFmpeg's scale filter within 1 code value") {
    REQUIRE(th::ctx());  // loads FFmpeg
    struct Case {
        int w, h;
        bool gradient;
    };
    for (Case c : {Case{1920, 1080, false}, Case{1920, 1080, true}, Case{640, 360, false}, Case{64, 64, false}, Case{64, 64, true},
                   Case{1918, 1082, false}}) {
        CAPTURE(c.w);
        CAPTURE(c.h);
        CAPTURE(c.gradient);
        FramePtr src = make_vuya(c.w, c.h, c.gradient, (unsigned)(c.w * 31 + c.h));
        FramePtr ref = via_scale_filter(src.get());
        FramePtr one = alloc(AV_PIX_FMT_YUV420P, c.w, c.h), many = alloc(AV_PIX_FMT_YUV420P, c.w, c.h);
        vuya_to_yuv420p(src.get(), one.get(), 1);
        vuya_to_yuv420p(src.get(), many.get(), 6);
        Diff d = compare(one.get(), ref.get());
        CHECK(d.luma_max == 0);
        CHECK(d.chroma_max <= 1);
        CHECK(d.chroma_exact > 0.4);  // the rest is swscale's coefficient rounding, worst on steep ramps
        Diff t = compare(one.get(), many.get());
        CHECK(t.luma_max == 0);  // bands are independent: threading changes nothing
        CHECK(t.chroma_max == 0);
    }
}

TEST_CASE("VUYA -> yuv420p fast path speed (1080p, informational)") {
    REQUIRE(th::ctx());
    FramePtr src = make_vuya(1920, 1080, false, 1);
    FramePtr dst = alloc(AV_PIX_FMT_YUV420P, 1920, 1080);
    for (int threads : {1, 6}) {
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 100; ++i) vuya_to_yuv420p(src.get(), dst.get(), threads);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 100;
        MESSAGE("vuya_to_yuv420p 1080p, threads=" << threads << ": " << ms << " ms/frame");
    }
    // Threads kept between frames (what an export uses) against threads started per frame.
    auto cpu_ms = [] {
#ifdef _WIN32
        FILETIME c, e, k, u;
        GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
        auto t = [](FILETIME f) { return (double)(((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e4; };
        return t(k) + t(u);
#else
        timespec ts{};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
    };
    for (int threads : {3, 4}) {
        FramePtr a = alloc(AV_PIX_FMT_YUV420P, 1920, 1080), b = alloc(AV_PIX_FMT_YUV420P, 1920, 1080);
        const int frames = 400;
        double c0 = cpu_ms();
        auto w0 = std::chrono::steady_clock::now();
        for (int i = 0; i < frames; ++i) vuya_to_yuv420p(src.get(), a.get(), threads);
        const double per_call_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count() / frames;
        const double per_call_cpu = (cpu_ms() - c0) / frames;
        Vuya420Converter conv(threads);
        conv.convert(src.get(), b.get());  // starts its threads
        c0 = cpu_ms();
        w0 = std::chrono::steady_clock::now();
        for (int i = 0; i < frames; ++i) conv.convert(src.get(), b.get());
        const double kept_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count() / frames;
        const double kept_cpu = (cpu_ms() - c0) / frames;
        MESSAGE("1080p, " << threads << " threads: started per frame " << per_call_ms << " ms (" << per_call_cpu << " ms CPU); kept " << kept_ms
                          << " ms (" << kept_cpu << " ms CPU)");
        CHECK(compare(a.get(), b.get()).luma_max == 0);
        CHECK(compare(a.get(), b.get()).chroma_max == 0);  // same bands, same bytes
    }
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) via_scale_filter(src.get());
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20;
    MESSAGE("scale filter (threads=1, incl. graph setup) 1080p: " << ms << " ms/frame");
}
