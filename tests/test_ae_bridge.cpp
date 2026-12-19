// The After Effects output module's SDK-free part (plugin/ae/src/ae_bridge): the options AE
// stores, AE's time and pixel formats, and an export driven the way AE's render queue
// drives an output module. The Adobe SDK layer itself can only be built and tried with the
// SDK and After Effects (docs/after-effects.md).
#include "helpers.h"

#include "../plugin/ae/src/ae_bridge.h"
#include "ae_pixels_reference.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

using namespace th;
using namespace rfx::ae;

// ---------------------------------------------------------------- options

TEST_CASE("AE options: round trip, AE's padding, and bytes that are not ours") {
    Options o{"scene-123", R"({"name":"Ünïcode ✓","nodes":[]})"};
    auto b = flatten(o);
    Options back;
    REQUIRE(inflate(b.data(), b.size(), back));
    CHECK(back.scene_id == o.scene_id);
    CHECK(back.scene_json == o.scene_json);

    auto padded = b;
    padded.resize(b.size() + 13, 0);  // AE rounds handle sizes up
    CHECK(inflate(padded.data(), padded.size(), back));

    Options empty;
    auto e = flatten(empty);
    CHECK(inflate(e.data(), e.size(), back));
    CHECK(back.scene_id.empty());

    for (size_t cut = 0; cut < b.size(); ++cut) CHECK_FALSE(inflate(b.data(), cut, back));  // truncated
    auto bad = b;
    bad[0] = 'X';
    CHECK_FALSE(inflate(bad.data(), bad.size(), back));  // another module's
    bad = b;
    bad[8] = 2;
    CHECK_FALSE(inflate(bad.data(), bad.size(), back));  // a newer layout
    bad = padded;
    bad.back() = 1;
    CHECK_FALSE(inflate(bad.data(), bad.size(), back));  // junk after the data
    bad = b;
    bad[12] = 0xff;
    bad[13] = 0xff;
    bad[14] = 0xff;
    bad[15] = 0x7f;  // id length far past the end
    CHECK_FALSE(inflate(bad.data(), bad.size(), back));
    CHECK_FALSE(inflate(nullptr, 100, back));
}

// ---------------------------------------------------------------- time

static int32_t fixed(double fps) { return (int32_t)std::lround(fps * 65536.0); }

TEST_CASE("AE frame rates become exact rationals") {
    struct Case {
        double fps;
        int num, den;
    } cases[] = {{23.976, 24000, 1001}, {24000.0 / 1001, 24000, 1001}, {29.97, 30000, 1001}, {59.94, 60000, 1001},
                 {119.88, 120000, 1001}, {47.952, 48000, 1001}, {24, 24, 1}, {25, 25, 1}, {30, 30, 1}, {50, 50, 1},
                 {60, 60, 1}, {1, 1, 1}, {12.5, 25, 2}, {15.5, 31, 2}};
    for (auto& c : cases) {
        auto r = fps_from_fixed(fixed(c.fps));
        CAPTURE(c.fps);
        CHECK(r.num == c.num);
        CHECK(r.den == c.den);
    }
    CHECK(fps_from_fixed(0).num == 0);
    CHECK(fps_from_fixed(-5).num == 0);
}

TEST_CASE("AE durations and sound times") {
    // 10 s of 29.97 is 299.7 frames: AE's comp has 300.
    CHECK(frames_in(10000, 1000, {30000, 1001}) == 300);
    CHECK(frames_in(100100, 30000, {30000, 1001}) == 100);
    CHECK(frames_in(5, 1, {25, 1}) == 125);
    CHECK(frames_in(1, 0, {25, 1}) == -1);
    CHECK(frames_in(-1, 1, {25, 1}) == -1);
    CHECK(sample_at(1001, 30000, 48000) == 1602);  // one NTSC frame
    CHECK(sample_at(3, 2, 44100) == 66150);
    CHECK(sample_at(5, 0, 48000) == 0);
}

TEST_CASE("the output path takes the scene's extension") {
    CHECK(with_extension("C:\\out\\Comp 1.mp4", "webm") == "C:\\out\\Comp 1.webm");
    CHECK(with_extension("C:\\out\\Comp 1.mp4", "mp4") == "C:\\out\\Comp 1.mp4");
    CHECK(with_extension("C:\\out\\Comp", "mkv") == "C:\\out\\Comp.mkv");
    CHECK(with_extension("C:\\my.folder\\Comp", "mkv") == "C:\\my.folder\\Comp.mkv");  // dot in a folder
    CHECK(with_extension("/a/b.c/name.tar.mp4", "mov") == "/a/b.c/name.tar.mov");
    CHECK(with_extension("C:\\out\\Comp.mp4", "") == "C:\\out\\Comp.mp4");
}

// ---------------------------------------------------------------- pixels

TEST_CASE("depths") {
    CHECK(depth_from_bits(24) == Depth::U8);
    CHECK(depth_from_bits(32) == Depth::U8);
    CHECK(depth_from_bits(48) == Depth::U16);
    CHECK(depth_from_bits(64) == Depth::U16);
    CHECK(depth_from_bits(96) == Depth::F32);
    CHECK(depth_from_bits(128) == Depth::F32);
    CHECK(output_depth_bits(false, false) == 24);
    CHECK(output_depth_bits(false, true) == 32);
    CHECK(output_depth_bits(true, false) == 48);
    CHECK(output_depth_bits(true, true) == 64);
    CHECK(bytes_per_pixel(Depth::U8) == 4);
    CHECK(bytes_per_pixel(Depth::U16) == 8);
    CHECK(bytes_per_pixel(Depth::F32) == 16);
}

TEST_CASE("depth advice when the output module's Depth doesn't fit the scene") {
    CHECK(depth_advice(0, true, true).empty());  // AE gave no depth
    CHECK(depth_advice(24, false, false).empty());
    CHECK(depth_advice(32, false, true).empty());
    CHECK(depth_advice(64, true, true).empty());
    CHECK(depth_advice(128, true, true).empty());  // float covers deep
    CHECK(depth_advice(96, true, false).empty());
    CHECK(depth_advice(24, false, true).find("alpha") != std::string::npos);
    CHECK(depth_advice(48, true, true).find("alpha") != std::string::npos);
    const std::string both = depth_advice(24, true, true);
    CHECK(both.find("alpha") != std::string::npos);
    CHECK(both.find("Trillions") != std::string::npos);
    CHECK(depth_advice(32, true, true).find("alpha") == std::string::npos);
}

namespace {
// One-pixel conversion helpers: AE pixel {a, r, g, b} in, BGRA out.
std::vector<uint8_t> px8(uint8_t a, uint8_t r, uint8_t g, uint8_t b, AlphaMode m, bool keep) {
    uint8_t s[4] = {a, r, g, b}, d[4] = {};
    argb_to_bgra(s, 4, 1, 1, Depth::U8, m, keep, d, 4, Depth::U8);
    return {d, d + 4};
}
std::vector<uint16_t> px16(uint16_t a, uint16_t r, uint16_t g, uint16_t b, AlphaMode m, bool keep) {
    uint16_t s[4] = {a, r, g, b}, d[4] = {};
    argb_to_bgra(s, 8, 1, 1, Depth::U16, m, keep, d, 8, Depth::U16);
    return {d, d + 4};
}
std::vector<float> pxf(float a, float r, float g, float b, AlphaMode m, bool keep) {
    float s[4] = {a, r, g, b}, d[4] = {};
    argb_to_bgra(s, 16, 1, 1, Depth::F32, m, keep, d, 16, Depth::F32);
    return {d, d + 4};
}
using V8 = std::vector<uint8_t>;
using V16 = std::vector<uint16_t>;
}  // namespace

TEST_CASE("8-bit ARGB -> BGRA: channel order, alpha kept or composited on black") {
    const auto P = AlphaMode::Premultiplied, S = AlphaMode::Straight;
    CHECK(px8(255, 10, 20, 30, P, false) == V8{30, 20, 10, 255});
    CHECK(px8(255, 10, 20, 30, S, true) == V8{30, 20, 10, 255});
    // Half-transparent red: premultiplied 128 at alpha 128.
    CHECK(px8(128, 128, 0, 0, P, false) == V8{0, 0, 128, 255});  // on black: as is
    CHECK(px8(128, 128, 0, 0, P, true) == V8{0, 0, 255, 128});   // straight for the encoder
    CHECK(px8(128, 255, 0, 0, S, false) == V8{0, 0, 128, 255});  // straight x alpha
    CHECK(px8(128, 255, 0, 0, S, true) == V8{0, 0, 255, 128});
    CHECK(px8(0, 50, 50, 50, P, true) == V8{0, 0, 0, 0});        // fully transparent
    CHECK(px8(0, 50, 50, 50, S, false) == V8{0, 0, 0, 255});
    CHECK(px8(100, 200, 0, 0, P, true)[2] == 255);               // bad premultiplied data clamps
}

TEST_CASE("16-bit ARGB -> BGRA on AE's 0..32768 scale") {
    const auto P = AlphaMode::Premultiplied, S = AlphaMode::Straight;
    CHECK(px16(32768, 1, 2, 3, P, false) == V16{3, 2, 1, 32768});
    CHECK(px16(16384, 16384, 0, 0, P, true) == V16{0, 0, 32768, 16384});
    CHECK(px16(16384, 32768, 0, 0, S, false) == V16{0, 0, 16384, 32768});
    CHECK(px16(40000, 5, 5, 5, P, false) == V16{5, 5, 5, 32768});  // out-of-range alpha clamps
}

TEST_CASE("float ARGB -> BGRA keeps superwhite") {
    auto d = pxf(1.0f, 2.5f, 0.5f, -0.1f, AlphaMode::Premultiplied, false);
    CHECK(d[0] == doctest::Approx(-0.1f));
    CHECK(d[1] == doctest::Approx(0.5f));
    CHECK(d[2] == doctest::Approx(2.5f));
    CHECK(d[3] == doctest::Approx(1.0f));
    d = pxf(0.5f, 0.25f, 0.5f, 1.0f, AlphaMode::Premultiplied, true);
    CHECK(d[0] == doctest::Approx(2.0f));
    CHECK(d[1] == doctest::Approx(1.0f));
    CHECK(d[2] == doctest::Approx(0.5f));
    CHECK(d[3] == doctest::Approx(0.5f));
}

TEST_CASE("conversion between depths, row strides and padding") {
    // 2x2, 8-bit source with padded rows -> 16-bit and float.
    const int W = 2, H = 2;
    std::vector<uint8_t> src(H * 12, 0xee);  // 4 bytes of padding per row
    const uint8_t pixels[4][4] = {{255, 255, 0, 0}, {255, 0, 255, 0}, {255, 0, 0, 255}, {255, 255, 255, 255}};
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) std::memcpy(&src[y * 12 + x * 4], pixels[y * W + x], 4);

    std::vector<uint16_t> d16(W * H * 4);
    argb_to_bgra(src.data(), 12, W, H, Depth::U8, AlphaMode::Premultiplied, false, d16.data(), W * 8, Depth::U16);
    CHECK(V16(d16.begin(), d16.begin() + 4) == V16{0, 0, 32768, 32768});      // red
    CHECK(V16(d16.begin() + 12, d16.end()) == V16{32768, 32768, 32768, 32768});  // white

    std::vector<float> df(W * H * 4);
    argb_to_bgra(src.data(), 12, W, H, Depth::U8, AlphaMode::Premultiplied, false, df.data(), W * 16, Depth::F32);
    CHECK(df[4 * 1 + 1] == doctest::Approx(1.0f));  // green's G
    CHECK(df[4 * 2 + 0] == doctest::Approx(1.0f));  // blue's B

    // Float ARGB down to 8 bits: rounded and clamped.
    const float fsrc[8] = {1.0f, 0.5f, 1.7f, -0.2f, 1.0f, 0.0f, 0.0f, 1.0f};
    uint8_t back[8];
    argb_to_bgra(fsrc, 32, 2, 1, Depth::F32, AlphaMode::Premultiplied, false, back, 8, Depth::U8);
    CHECK(V8(back, back + 4) == V8{0, 255, 128, 255});
    CHECK(V8(back + 4, back + 8) == V8{255, 0, 0, 255});
}


TEST_CASE("pixel fast paths give the same bytes as the plain formulas") {
    const Depth depths[] = {Depth::U8, Depth::U16, Depth::F32};
    const AlphaMode modes[] = {AlphaMode::Premultiplied, AlphaMode::Straight};
    // Every 8-bit alpha against every 8-bit value: 256 rows of 256 pixels, each pixel {a, c, 255-c, c^0x5a}.
    {
        const int W = 256, H = 256;
        std::vector<uint8_t> src((size_t)W * H * 4);
        for (int a = 0; a < H; ++a)
            for (int c = 0; c < W; ++c) {
                uint8_t* p = &src[((size_t)a * W + c) * 4];
                p[0] = (uint8_t)a, p[1] = (uint8_t)c, p[2] = (uint8_t)(255 - c), p[3] = (uint8_t)(c ^ 0x5a);
            }
        for (auto m : modes)
            for (bool keep : {false, true})
                for (auto dd : depths) {
                    const size_t rb = (size_t)W * bytes_per_pixel(dd);
                    std::vector<uint8_t> want(rb * H), got(rb * H);
                    ref::argb_to_bgra(src.data(), W * 4, W, H, Depth::U8, m, keep, want.data(), rb, dd);
                    argb_to_bgra(src.data(), W * 4, W, H, Depth::U8, m, keep, got.data(), rb, dd);
                    INFO("8-bit to depth " << (int)dd << ", keep " << keep << ", straight " << (m == AlphaMode::Straight));
                    CHECK(want == got);
                }
    }
    // Every 16-bit alpha with the edge values, keeping the alpha (where the division happens).
    {
        const int W = 32769;
        const uint16_t values[][3] = {{0, 1, 2}, {16383, 16384, 16385}, {32767, 32768, 32769}, {40000, 65534, 65535}};
        for (const auto& v : values) {
            std::vector<uint16_t> src((size_t)W * 4), want(src.size()), got(src.size());
            for (int a = 0; a < W; ++a) {
                src[a * 4] = (uint16_t)a;
                for (int k = 0; k < 3; ++k) src[a * 4 + 1 + k] = v[k];
            }
            ref::argb_to_bgra(src.data(), W * 8, W, 1, Depth::U16, AlphaMode::Premultiplied, true, want.data(), W * 8, Depth::U16);
            argb_to_bgra(src.data(), W * 8, W, 1, Depth::U16, AlphaMode::Premultiplied, true, got.data(), W * 8, Depth::U16);
            INFO("16-bit values " << v[0] << ", " << v[1] << ", " << v[2]);
            CHECK(want == got);
        }
    }
    // Random frames at every depth, with odd widths (the tails after the vector loops) and padded
    // rows. 16-bit values go past AE's 32768 and floats outside 0..1, as bad data might.
    uint32_t seed = 12345;
    auto rnd = [&] { return seed = seed * 1664525u + 1013904223u; };
    for (auto sd : depths)
        for (int w : {1, 3, 7, 64, 333}) {
            const int h = 5;
            const size_t srb = (size_t)w * bytes_per_pixel(sd) + 12;
            std::vector<uint8_t> src(srb * h);
            for (int y = 0; y < h; ++y)
                for (int i = 0; i < w * 4; ++i) {
                    uint8_t* row = &src[y * srb];
                    const uint32_t r = rnd() >> 8;
                    // Even rows: opaque runs with a see-through pixel every ninth; odd rows: a third opaque.
                    const bool opaque = i % 4 == 0 && (y % 2 == 0 ? (i / 4) % 9 != 4 : r % 3 == 0);
                    if (sd == Depth::U8) row[i] = (uint8_t)(opaque ? 255 : r);
                    else if (sd == Depth::U16) reinterpret_cast<uint16_t*>(row)[i] = (uint16_t)(opaque ? 32768 : r % 40000);
                    else reinterpret_cast<float*>(row)[i] = (float)(r % 3000) / 2000.0f - 0.25f;
                }
            for (auto m : modes)
                for (bool keep : {false, true})
                    for (auto dd : depths) {
                        const size_t drb = (size_t)w * bytes_per_pixel(dd) + 8;
                        std::vector<uint8_t> want(drb * h, 0xcd), got(drb * h, 0xcd);
                        ref::argb_to_bgra(src.data(), srb, w, h, sd, m, keep, want.data(), drb, dd);
                        argb_to_bgra(src.data(), srb, w, h, sd, m, keep, got.data(), drb, dd);
                        INFO("depth " << (int)sd << " to " << (int)dd << ", width " << w << ", keep " << keep
                                      << ", straight " << (m == AlphaMode::Straight));
                        CHECK(want == got);
                    }
        }
}

TEST_CASE("AE sound -> float") {
    const uint8_t u8[] = {0, 128, 255};
    const int16_t s16[] = {-32768, 0, 16384};
    const int32_t s32[] = {INT32_MIN, 0, 1 << 30};
    const float f32[] = {-1.0f, 0.0f, 0.25f};
    float out[3];
    audio_to_float(u8, SampleFormat::U8, 3, out);
    CHECK(out[0] == doctest::Approx(-1.0f));
    CHECK(out[1] == doctest::Approx(0.0f));
    CHECK(out[2] == doctest::Approx(127.0f / 128));
    audio_to_float(s16, SampleFormat::S16, 3, out);
    CHECK(out[0] == doctest::Approx(-1.0f));
    CHECK(out[2] == doctest::Approx(0.5f));
    audio_to_float(s32, SampleFormat::S32, 3, out);
    CHECK(out[0] == doctest::Approx(-1.0f));
    CHECK(out[2] == doctest::Approx(0.5f));
    audio_to_float(f32, SampleFormat::F32, 3, out);
    CHECK(out[2] == 0.25f);
    CHECK(bytes_per_sample(SampleFormat::U8) == 1);
    CHECK(bytes_per_sample(SampleFormat::S16) == 2);
    CHECK(bytes_per_sample(SampleFormat::S32) == 4);
}

// ---------------------------------------------------------------- the export, against a recording core

namespace {
// Stands in for the core: records what the export pushes.
struct Recorder {
    std::vector<int64_t> pts;
    std::vector<uint8_t> first_byte;  // first byte of each frame, to tell them apart
    std::vector<float> audio;         // interleaved
    std::vector<std::pair<int64_t, int64_t>> audio_vs_video;  // (samples after the push, frames at the time)
    int channels = 2;
    bool finished = false, cancelled = false, destroyed = false;
    rk_result fail_video_at = RK_OK;
    std::string host_path;
    rk_stream_info vi{};
    rk_audio_info ai{};
    bool had_audio = false;
};
Recorder* g_rec = nullptr;
int g_dummy;

rk_result RK_CALL f_begin(rk_context*, const rk_export_desc* d, rk_export** out) {
    g_rec->host_path = d->host_output_path;
    if (d->video) g_rec->vi = *d->video;
    g_rec->had_audio = d->audio_count > 0;
    if (d->audio_count) g_rec->ai = *d->audio, g_rec->channels = d->audio->channels;
    *out = reinterpret_cast<rk_export*>(&g_dummy);
    return RK_OK;
}
rk_result RK_CALL f_video(rk_export*, const rk_video_frame* f) {
    if (g_rec->fail_video_at != RK_OK && g_rec->pts.size() == 3) return g_rec->fail_video_at;
    g_rec->pts.push_back(f->pts);
    g_rec->first_byte.push_back(f->planes[0][0]);
    return RK_OK;
}
rk_result RK_CALL f_audio(rk_export*, uint32_t idx, const float* const* p, int32_t n) {
    REQUIRE(idx == 0);
    g_rec->audio.insert(g_rec->audio.end(), p[0], p[0] + (size_t)n * g_rec->channels);
    g_rec->audio_vs_video.push_back({(int64_t)(g_rec->audio.size() / g_rec->channels), (int64_t)g_rec->pts.size()});
    return RK_OK;
}
rk_result RK_CALL f_finish(rk_export*) {
    g_rec->finished = true;
    return RK_OK;
}
void RK_CALL f_cancel(rk_export*) { g_rec->cancelled = true; }
const char* RK_CALL f_err(rk_export*) { return "recorder says no"; }
void RK_CALL f_destroy(rk_export*) { g_rec->destroyed = true; }

CoreFns recorder_fns() {
    CoreFns f;
    f.begin = f_begin;
    f.push_video = f_video;
    f.push_audio = f_audio;
    f.finish = f_finish;
    f.cancel = f_cancel;
    f.last_error = f_err;
    f.destroy = f_destroy;
    return f;
}

ExportSpec small_spec(bool audio) {
    ExportSpec s;
    s.path = "out.mkv";
    s.width = 2;
    s.height = 2;
    s.fps = {25, 1};
    s.total_frames = 10;
    s.audio = audio;
    s.sample_rate = 1000;  // 40 samples a frame, to keep the numbers readable
    return s;
}

std::vector<uint8_t> argb_frame(uint8_t value, int w = 2, int h = 2) {
    std::vector<uint8_t> f((size_t)w * h * 4, value);
    for (size_t i = 0; i < f.size(); i += 4) f[i] = 255;  // opaque
    return f;
}
}  // namespace

TEST_CASE("AE export: repeats, gaps and frames sent twice keep AE's timing") {
    Recorder rec;
    g_rec = &rec;
    {
        Export ex;
        REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), small_spec(false)) == RK_OK);
        CHECK(rec.vi.fps_num == 25);
        CHECK(rec.vi.timebase_den == 25);
        CHECK(rec.vi.pixel_format == RK_PIX_BGRA8);
        CHECK(rec.vi.color_primaries == 1);
        CHECK_FALSE(rec.had_audio);
        auto a = argb_frame(1), b = argb_frame(2), c = argb_frame(3);
        REQUIRE(ex.add_frame(0, 3, a.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);  // 0,1,2
        REQUIRE(ex.add_frame(5, 1, b.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);  // gap 3,4 = a
        REQUIRE(ex.add_frame(4, 3, c.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);  // 4,5 done: 6
        REQUIRE(ex.add_frame(2, 1, c.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);  // all done
        CHECK(ex.add_frame(7, 1, c.data(), 8, 4, 4, Depth::U8, AlphaMode::Premultiplied) == RK_E_INVALID_ARG);
        CHECK(ex.error().find("4x4") != std::string::npos);
        REQUIRE(ex.finish() == RK_OK);
        CHECK(ex.frames_sent() == 7);
    }
    CHECK(rec.pts == std::vector<int64_t>{0, 1, 2, 3, 4, 5, 6});
    // BGRA of {255, v, v, v}: the first byte is blue = v.
    CHECK(rec.first_byte == std::vector<uint8_t>{1, 1, 1, 1, 1, 2, 3});
    CHECK(rec.finished);
    CHECK_FALSE(rec.cancelled);
    CHECK(rec.destroyed);
}

TEST_CASE("AE export: a first frame after the start fills the start") {
    Recorder rec;
    g_rec = &rec;
    Export ex;
    REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), small_spec(false)) == RK_OK);
    auto a = argb_frame(9);
    REQUIRE(ex.add_frame(2, 1, a.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);
    CHECK(rec.pts == std::vector<int64_t>{0, 1, 2});
}

TEST_CASE("AE export: sound chunks with gaps and overlaps, paced to the video, padded at the end") {
    Recorder rec;
    g_rec = &rec;
    {
        Export ex;
        auto spec = small_spec(true);
        spec.channels = 1;
        REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), spec) == RK_OK);
        CHECK(rec.ai.channels == 1);
        CHECK(rec.ai.planar_float == 0);
        CHECK(rec.ai.track_index == -1);
        // AE may start at a negative composition time. Only the first chunk sets our origin.
        int64_t origin = 5000;
        SUBCASE("positive start time") {}
        SUBCASE("negative start time") { origin = -5000; }
        std::vector<int16_t> s(1000, 16384);
        REQUIRE(ex.add_audio(origin, s.data(), SampleFormat::S16, 1000) == RK_OK);  // 0..999
        REQUIRE(ex.add_audio(origin + 1500, s.data(), SampleFormat::S16, 500) == RK_OK);   // gap 1000..1499, 1500..1999
        REQUIRE(ex.add_audio(origin + 1900, s.data(), SampleFormat::S16, 200) == RK_OK);   // 1900..2099: 2000..2099 new
        CHECK(ex.samples_sent() == 1000);  // one second ahead of no video
        auto f = argb_frame(1);
        for (int i = 0; i < 10; ++i)
            REQUIRE(ex.add_frame(i, 1, f.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);
        CHECK(ex.samples_sent() == 1400);  // 10 frames = 400 samples, + 1 s
        REQUIRE(ex.finish() == RK_OK);
        CHECK(ex.samples_sent() == 2100);  // all of AE's sound (longer than the video)
    }
    REQUIRE(rec.audio.size() == 2100);
    CHECK(rec.audio[0] == doctest::Approx(0.5f));
    CHECK(rec.audio[999] == doctest::Approx(0.5f));
    CHECK(rec.audio[1000] == 0.0f);
    CHECK(rec.audio[1499] == 0.0f);
    CHECK(rec.audio[1500] == doctest::Approx(0.5f));
    CHECK(rec.audio[2099] == doctest::Approx(0.5f));
    for (auto [samples, frames] : rec.audio_vs_video)
        if (frames < 10) CHECK(samples <= frames * 40 + 1000);
}

TEST_CASE("AE export: short sound is padded to the video; no sound from AE gives silence") {
    for (bool from_host : {true, false}) {
        Recorder rec;
        g_rec = &rec;
        Export ex;
        auto spec = small_spec(true);
        spec.audio_from_host = from_host;
        REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), spec) == RK_OK);
        std::vector<float> s(2 * 100, 0.25f);
        REQUIRE(ex.add_audio(0, s.data(), SampleFormat::F32, 100) == RK_OK);
        auto f = argb_frame(1);
        REQUIRE(ex.add_frame(0, 10, f.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_OK);
        REQUIRE(ex.finish() == RK_OK);
        CHECK(ex.samples_sent() == 400);  // 10 frames at 25 fps, 1000 Hz
        REQUIRE(rec.audio.size() == 800);
        CHECK(rec.audio[0] == (from_host ? 0.25f : 0.0f));
        CHECK(rec.audio[199] == (from_host ? 0.25f : 0.0f));
        CHECK(rec.audio[200] == 0.0f);
    }
}

TEST_CASE("AE export: a core error stops it, and an unfinished export is cancelled") {
    Recorder rec;
    g_rec = &rec;
    rec.fail_video_at = RK_E_IO;
    {
        Export ex;
        REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), small_spec(false)) == RK_OK);
        auto f = argb_frame(1);
        CHECK(ex.add_frame(0, 5, f.data(), 8, 2, 2, Depth::U8, AlphaMode::Premultiplied) == RK_E_IO);
        CHECK(ex.error() == "recorder says no");
    }
    CHECK(rec.cancelled);
    CHECK(rec.destroyed);
    CHECK_FALSE(rec.finished);
}

TEST_CASE("AE export: HDR and deep colour reach the core") {
    Recorder rec;
    g_rec = &rec;
    Export ex;
    auto spec = small_spec(false);
    spec.depth = Depth::F32;
    spec.hdr = "pq";
    spec.alpha = true;
    REQUIRE(ex.begin(recorder_fns(), nullptr, reinterpret_cast<rk_scene*>(&g_dummy), spec) == RK_OK);
    CHECK(rec.vi.pixel_format == RK_PIX_BGRA32F);
    CHECK(rec.vi.color_primaries == 9);
    CHECK(rec.vi.color_transfer == 16);
    CHECK(rec.vi.has_alpha == 1);
}

// ---------------------------------------------------------------- real encodes through the core

namespace {
CoreFns real_fns() {
    CoreFns f;
    f.begin = rk_export_begin;
    f.push_video = rk_export_push_video;
    f.push_audio = rk_export_push_audio;
    f.finish = rk_export_finish;
    f.cancel = rk_export_cancel;
    f.last_error = rk_export_last_error;
    f.destroy = rk_export_destroy;
    f.context_last_error = rk_context_last_error;
    return f;
}
rk_scene* load(const json& j) {
    rk_scene* sc = nullptr;
    REQUIRE_MESSAGE(rk_scene_load_json(ctx(), j.dump().c_str(), &sc) == RK_OK, rk_context_last_error(ctx()));
    return sc;
}
std::vector<uint8_t> read_all(const std::string& path) {
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
}  // namespace

TEST_CASE("AE export through the core: lossless BGRA with alpha, AE's timing and sound") {
    const int W = 64, H = 36;
    auto j = simple_scene("ffv1", {{"pixelFormat", "bgra"}}, "matroska", "flac");
    rk_scene* sc = load(j);
    auto out = with_extension(out_path("ae-ffv1.xyz"), "mkv");

    ExportSpec spec;
    spec.path = out;
    spec.width = W;
    spec.height = H;
    spec.fps = fps_from_fixed(fixed(29.97));
    spec.total_frames = 30;
    spec.alpha = true;
    spec.audio = true;
    spec.sample_rate = 48000;

    // Frame n: premultiplied 16-bit ARGB, a ramp across x, alpha 50 % on the right half.
    auto make = [&](int n) {
        std::vector<uint16_t> f((size_t)W * H * 4);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                uint16_t* p = &f[((size_t)y * W + x) * 4];
                const uint32_t a = x < W / 2 ? 32768 : 16384;
                p[0] = (uint16_t)a;
                p[1] = (uint16_t)((uint32_t)(x * 512) * a / 32768);       // red ramp
                p[2] = (uint16_t)((uint32_t)(n * 1000) * a / 32768);      // green = frame
                p[3] = (uint16_t)((uint32_t)(y * 900) * a / 32768);       // blue ramp
            }
        return f;
    };
    {
        Export ex;
        REQUIRE_MESSAGE(ex.begin(real_fns(), ctx(), sc, spec) == RK_OK, ex.error());
        std::vector<float> tone(1602 * 2);
        int64_t s0 = 0;
        for (int n = 0; n < 30; n += 2) {
            auto f = make(n);
            // AE sends 16-bit worlds for an 8-bit output when the project is 16 bpc.
            REQUIRE_MESSAGE(ex.add_frame(n, 2, f.data(), W * 8, W, H, Depth::U16, AlphaMode::Premultiplied) == RK_OK,
                            ex.error());
            for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.1f * std::sin((s0 + (int64_t)i / 2) * 0.05f);
            REQUIRE(ex.add_audio(s0, tone.data(), SampleFormat::F32, 1602) == RK_OK);
            s0 += 1602;
        }
        REQUIRE_MESSAGE(ex.finish() == RK_OK, ex.error());
    }
    rk_scene_destroy(sc);

    auto p = ffprobe(out);
    REQUIRE(p["streams"].size() == 2);
    auto& v = p["streams"][0];
    CHECK(v["codec_name"] == "ffv1");
    CHECK(v["pix_fmt"] == "bgra");
    CHECK(v["nb_read_frames"] == "30");
    CHECK(v["r_frame_rate"] == "30000/1001");
    auto& a = p["streams"][1];
    CHECK(a["codec_name"] == "flac");
    CHECK(a["channels"] == 2);

    // Decode frame 4 (from AE frame 4, shown twice) back to BGRA and check straight alpha.
    auto raw = out_path("ae-ffv1-frame4.bgra");
    run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y -i \"" + out + "\" -vf \"select=eq(n\\,5)\" -frames:v 1 -f rawvideo -pix_fmt bgra \"" +
        raw + "\"");
    auto px = read_all(raw);
    REQUIRE(px.size() == (size_t)W * H * 4);
    auto at = [&](int x, int y) { return &px[((size_t)y * W + x) * 4]; };
    const uint8_t* l = at(10, 20);
    CHECK(l[3] == 255);
    CHECK(std::abs((int)l[2] - (int)std::lround(10 * 512 / 32768.0 * 255)) <= 1);  // red
    CHECK(std::abs((int)l[1] - (int)std::lround(4000 / 32768.0 * 255)) <= 1);      // green: frame 4
    CHECK(std::abs((int)l[0] - (int)std::lround(20 * 900 / 32768.0 * 255)) <= 1);  // blue
    const uint8_t* r = at(50, 20);
    CHECK(std::abs((int)r[3] - 128) <= 1);
    CHECK(std::abs((int)r[2] - (int)std::lround(50 * 512 / 32768.0 * 255)) <= 2);  // unpremultiplied
}

TEST_CASE("AE export through the core: a scene without alpha is composited on black, 8-bit H.264 + AAC") {
    if (!usable_encoder("libx264")) return;
    const int W = 160, H = 90;
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "mp4", "aac");
    rk_scene* sc = load(j);
    ExportSpec spec;
    spec.path = out_path("ae-h264.mp4");
    spec.width = W;
    spec.height = H;
    spec.fps = {25, 1};
    spec.total_frames = 25;
    spec.audio = true;
    spec.audio_from_host = false;  // AE's output module has audio off
    {
        Export ex;
        REQUIRE_MESSAGE(ex.begin(real_fns(), ctx(), sc, spec) == RK_OK, ex.error());
        std::vector<uint8_t> f((size_t)W * H * 4);
        for (size_t i = 0; i < f.size(); i += 4) f[i] = 0, f[i + 1] = 200, f[i + 2] = 50, f[i + 3] = 50;  // transparent
        REQUIRE(ex.add_frame(0, 25, f.data(), W * 4, W, H, Depth::U8, AlphaMode::Straight) == RK_OK);
        REQUIRE_MESSAGE(ex.finish() == RK_OK, ex.error());
    }
    rk_scene_destroy(sc);
    auto p = ffprobe(spec.path);
    REQUIRE(p["streams"].size() == 2);
    CHECK(p["streams"][0]["nb_read_frames"] == "25");
    CHECK(p["streams"][1]["codec_name"] == "aac");
    double dur = std::stod(p["format"]["duration"].get<std::string>());
    CHECK(dur == doctest::Approx(1.0).epsilon(0.1));
    // Straight-alpha pixels with alpha 0 on black are black.
    auto raw = out_path("ae-h264-frame0.rgb");
    run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y -i \"" + spec.path + "\" -frames:v 1 -f rawvideo -pix_fmt rgb24 \"" + raw + "\"");
    auto px = read_all(raw);
    REQUIRE(px.size() == (size_t)W * H * 3);
    CHECK(px[(45 * W + 80) * 3] < 24);
    CHECK(px[(45 * W + 80) * 3 + 1] < 24);
}

TEST_CASE("AE export through the core: a broken scene's error reaches the user") {
    auto j = simple_scene("no_such_encoder_xyz", json::object(), "matroska");
    rk_scene* sc = nullptr;
    if (rk_scene_load_json(ctx(), j.dump().c_str(), &sc) != RK_OK) return;  // rejected even earlier: fine
    ExportSpec spec;
    spec.path = out_path("ae-broken.mkv");
    spec.width = 16;
    spec.height = 16;
    Export ex;
    CHECK(ex.begin(real_fns(), ctx(), sc, spec) != RK_OK);
    CHECK_FALSE(ex.error().empty());
    CHECK_FALSE(ex.started());
    rk_scene_destroy(sc);
}
