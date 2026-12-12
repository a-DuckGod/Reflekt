// Super-whites (luma above 940 in 10-bit, Y > 1.0) from the host to the encoded file.
// M5 left this unproven: the bench source had no luma above 940, so nothing showed whether
// the P010 and float VUYA paths keep it all the way through the encoder's format conversion.
// Here every frame carries bands at known 10-bit codes, the export is lossless FFV1 10-bit,
// and the file is decoded back to check each band's luma.
#include "helpers.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include <libavutil/pixfmt.h>
}

using namespace th;

namespace {

// 10-bit luma codes of the four horizontal bands, top to bottom: black, nominal white,
// two super-whites (1019 is the highest code limited range allows).
constexpr int kBands[4] = {64, 940, 1000, 1019};
constexpr int kW = 320, kH = 180;

int band_of_row(int y, int h) { return std::min(3, y * 4 / h); }

struct HostPixels {
    std::vector<uint16_t> luma, chroma;  // P010
    std::vector<float> vuya;             // VUYA float
};

// P010 as Premiere hands it out: a top-down Y plane, then interleaved Cb/Cr, 10-bit values
// in the high bits of 16.
void fill_p010(const rk_stream_info& info, HostPixels& px, rk_video_frame& f) {
    px.luma.assign((size_t)info.width * info.height, 0);
    px.chroma.assign((size_t)info.width * (info.height / 2), (uint16_t)(512 << 6));
    for (int y = 0; y < info.height; ++y)
        std::fill_n(px.luma.begin() + (ptrdiff_t)y * info.width, info.width, (uint16_t)(kBands[band_of_row(y, info.height)] << 6));
    std::memset(f.planes, 0, sizeof f.planes);
    std::memset(f.strides, 0, sizeof f.strides);
    f.planes[0] = reinterpret_cast<const uint8_t*>(px.luma.data());
    f.strides[0] = info.width * 2;
    f.planes[1] = reinterpret_cast<const uint8_t*>(px.chroma.data());
    f.strides[1] = info.width * 2;
}

// Packed float V, U, Y, A with Y = 0..1 for black..white, so a super-white is above 1.
void fill_vuya32f(const rk_stream_info& info, HostPixels& px, rk_video_frame& f) {
    px.vuya.assign((size_t)info.width * info.height * 4, 0.0f);
    for (int y = 0; y < info.height; ++y) {
        const float luma = (float)(kBands[band_of_row(y, info.height)] - 64) / 876.0f;
        for (int x = 0; x < info.width; ++x) {
            float* p = &px.vuya[((size_t)y * info.width + x) * 4];
            p[0] = 0.0f;  // V
            p[1] = 0.0f;  // U
            p[2] = luma;
            p[3] = 1.0f;
        }
    }
    std::memset(f.planes, 0, sizeof f.planes);
    std::memset(f.strides, 0, sizeof f.strides);
    f.planes[0] = reinterpret_cast<const uint8_t*>(px.vuya.data());
    f.strides[0] = info.width * 4 * (int)sizeof(float);
}

// First frame of `file` decoded to yuv420p10le, its luma plane only.
std::vector<uint16_t> decode_luma(const std::string& file) {
    std::string raw = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + file + "\" -frames:v 1 -f rawvideo -pix_fmt yuv420p10le -");
    std::vector<uint16_t> y((size_t)kW * kH);
    REQUIRE(raw.size() >= y.size() * 2);
    std::memcpy(y.data(), raw.data(), y.size() * 2);
    return y;
}

// Packed float B, G, R, A at `level` (1.0 = white) for each band.
void fill_bgra32f(const rk_stream_info& info, std::vector<float>& px, const float (&levels)[4], rk_video_frame& f) {
    px.assign((size_t)info.width * info.height * 4, 0.0f);
    for (int y = 0; y < info.height; ++y) {
        const float v = levels[band_of_row(y, info.height)];
        for (int x = 0; x < info.width; ++x) {
            float* p = &px[((size_t)y * info.width + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 1.0f;
        }
    }
    std::memset(f.planes, 0, sizeof f.planes);
    std::memset(f.strides, 0, sizeof f.strides);
    f.planes[0] = reinterpret_cast<const uint8_t*>(px.data());
    f.strides[0] = info.width * 4 * (int)sizeof(float);
}

// The luma code most of a band's rows carry (rows at the band edges excepted).
int band_luma(const std::vector<uint16_t>& y, int band) {
    const int top = band * kH / 4 + 2, bottom = (band + 1) * kH / 4 - 2;
    std::vector<uint16_t> v;
    for (int r = top; r < bottom; ++r) v.insert(v.end(), y.begin() + (ptrdiff_t)r * kW, y.begin() + (ptrdiff_t)(r + 1) * kW);
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

}  // namespace

TEST_CASE("super-whites above 940 reach a 10-bit file from P010 and from float VUYA") {
    struct Case {
        const char* name;
        rk_pixel_format pix;
        void (*fill)(const rk_stream_info&, HostPixels&, rk_video_frame&);
        int tolerance;  // code values
    };
    // P010 is copied as is, so it must arrive exactly. Float VUYA is quantised to 16 bits
    // and back to 10, so it may round by one.
    const Case cases[] = {{"P010", RK_PIX_P010, fill_p010, 0}, {"VUYA float", RK_PIX_VUYA32F, fill_vuya32f, 1}};
    for (const auto& c : cases) {
        const std::string name = c.name;
        CAPTURE(name);
        HostPixels px;
        EncodeOpts o;
        o.width = kW;
        o.height = kH;
        o.frames = 3;
        o.pix = c.pix;
        o.audio_layout = "";
        o.frame = [&](const rk_stream_info& info, int64_t, rk_video_frame& f) { c.fill(info, px, f); };
        auto out = out_path(std::string("superwhite-") + (c.pix == RK_PIX_P010 ? "p010" : "vuya32f") + ".mkv");
        auto r = encode(simple_scene("ffv1", {{"pixelFormat", "yuv420p10le"}}, "matroska"), out, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        auto probe = ffprobe(out);
        REQUIRE(probe.contains("streams"));
        CHECK(probe["streams"][0]["pix_fmt"] == "yuv420p10le");
        auto y = decode_luma(out);
        for (int b = 0; b < 4; ++b) {
            CAPTURE(b);
            const int got = band_luma(y, b);
            MESSAGE(name << ": band " << kBands[b] << " -> " << got);
            CHECK(std::abs(got - kBands[b]) <= c.tolerance);
        }
    }
}

// HDR exports get RGB frames from Premiere (16-bit by default, float as the fallback), and
// PQ puts 10,000 nits at RGB 1.0, which is limited-range Y 940. Nothing real lies above that,
// so a super-white in HDR can only be an RGB value over 1.0. This pins down what happens to
// one: it lands where white does, with no wrap-around or overflow (and float below 0 lands
// at black, not under it).
//
// White lands at exactly 940. With FFmpeg 8.1's one-step swscale conversion it was 943 (about
// 0.35 % too much gain for any RGB deeper than 8 bits); export.cpp now converts deep RGB in
// two steps. See docs/M5-followup.md.
TEST_CASE("HDR: RGB values outside 0..1 land at black or white and no further") {
    struct Case {
        const char* name;
        rk_pixel_format pix;
        bool user_filter;  // float RGB is then clipped in the filter graph, not on import
    };
    const Case cases[] = {{"16-bit BGRA", RK_PIX_BGRA16, false}, {"float BGRA", RK_PIX_BGRA32F, false}, {"float BGRA + filter", RK_PIX_BGRA32F, true}};
    for (const auto& c : cases) {
        const std::string name = c.name;
        CAPTURE(name);
        const rk_pixel_format pix = c.pix;
        // Premiere's 16-bit frames can't go below 0; float ones can.
        const float levels[4] = {pix == RK_PIX_BGRA16 ? 0.0f : -0.1f, 1.0f, 1.05f, 1.2f};
        std::vector<float> px;
        std::vector<uint16_t> px16;
        EncodeOpts o;
        o.width = kW;
        o.height = kH;
        o.frames = 2;
        o.pix = pix;
        o.audio_layout = "";
        o.color_space = AVCOL_SPC_BT2020_NCL;
        o.color_primaries = AVCOL_PRI_BT2020;
        o.color_transfer = AVCOL_TRC_SMPTE2084;
        o.color_range = AVCOL_RANGE_MPEG;
        o.frame = [&](const rk_stream_info& info, int64_t, rk_video_frame& f) {
            fill_bgra32f(info, px, levels, f);
            if (pix != RK_PIX_BGRA16) return;
            // Premiere's 16-bit scale: 32768 is 1.0, so 1.05 and 1.2 are above it.
            px16.resize(px.size());
            for (size_t i = 0; i < px.size(); ++i) px16[i] = (uint16_t)std::min(65535.0f, px[i] * 32768.0f + 0.5f);
            f.planes[0] = reinterpret_cast<const uint8_t*>(px16.data());
            f.strides[0] = info.width * 4 * (int)sizeof(uint16_t);
        };
        auto j = simple_scene("ffv1", {{"pixelFormat", "yuv420p10le"}}, "matroska");
        j["nodes"][0]["data"] = {{"colorSpace", "bt2020nc"}, {"colorPrimaries", "bt2020"}, {"colorTransfer", "smpte2084"}, {"colorRange", "tv"}};
        if (c.user_filter) {  // the bands run across the frame, so a mirror leaves them as they are
            node(j, "flip", "filter", {{"filter", "hflip"}, {"media", "video"}});
            for (auto& l : j["links"])
                if (l["from"]["node"] == "vin") l["to"]["node"] = "flip";
            link(j, "flip", "venc");
        }
        auto out = out_path("superwhite-hdr-" + std::to_string(&c - cases) + ".mkv");
        auto r = encode(j, out, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        auto y = decode_luma(out);
        MESSAGE(name << ": " << levels[0] << " -> " << band_luma(y, 0) << ", 1.0 -> " << band_luma(y, 1) << ", 1.05 -> " << band_luma(y, 2)
                     << ", 1.2 -> " << band_luma(y, 3));
        CHECK(band_luma(y, 0) == 64);
        CHECK(band_luma(y, 1) == 940);
        CHECK(band_luma(y, 2) == 940);
        CHECK(band_luma(y, 3) == 940);
    }
}

namespace {

// The value most of a band's rows carry in one plane of `w` x `h` (rows at band edges excepted).
int band_value(const uint16_t* plane, int w, int h, int band) {
    const int top = band * h / 4 + 2, bottom = (band + 1) * h / 4 - 2;
    std::vector<uint16_t> v(plane + (ptrdiff_t)top * w, plane + (ptrdiff_t)bottom * w);
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

}  // namespace

// Colours, not only white: deep RGB primaries and a mid grey reach a BT.2020 10-bit file within
// one code value of the BT.2020 formula. The one-step swscale conversion missed by 2-3 codes.
TEST_CASE("HDR: deep RGB colours reach 10-bit BT.2020 YUV within one code value") {
    struct Rgb { float r, g, b; };
    const Rgb bands[4] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.5f, 0.5f, 0.5f}};
    const double kr = 0.2627, kb = 0.0593, kg = 1 - kr - kb;
    for (rk_pixel_format pix : {RK_PIX_BGRA16, RK_PIX_BGRA32F}) {
        const std::string name = pix == RK_PIX_BGRA16 ? "16-bit BGRA" : "float BGRA";
        CAPTURE(name);
        std::vector<float> px;
        std::vector<uint16_t> px16;
        EncodeOpts o;
        o.width = kW;
        o.height = kH;
        o.frames = 2;
        o.pix = pix;
        o.audio_layout = "";
        o.color_space = AVCOL_SPC_BT2020_NCL;
        o.color_primaries = AVCOL_PRI_BT2020;
        o.color_transfer = AVCOL_TRC_SMPTE2084;
        o.color_range = AVCOL_RANGE_MPEG;
        o.frame = [&](const rk_stream_info& info, int64_t, rk_video_frame& f) {
            px.assign((size_t)info.width * info.height * 4, 0.0f);
            for (int y = 0; y < info.height; ++y)
                for (int x = 0; x < info.width; ++x) {
                    const Rgb& c = bands[band_of_row(y, info.height)];
                    float* p = &px[((size_t)y * info.width + x) * 4];
                    p[0] = c.b, p[1] = c.g, p[2] = c.r, p[3] = 1.0f;
                }
            std::memset(f.planes, 0, sizeof f.planes);
            std::memset(f.strides, 0, sizeof f.strides);
            f.planes[0] = reinterpret_cast<const uint8_t*>(px.data());
            f.strides[0] = info.width * 4 * (int)sizeof(float);
            if (pix != RK_PIX_BGRA16) return;
            px16.resize(px.size());
            for (size_t i = 0; i < px.size(); ++i) px16[i] = (uint16_t)(px[i] * 32768.0f + 0.5f);
            f.planes[0] = reinterpret_cast<const uint8_t*>(px16.data());
            f.strides[0] = info.width * 4 * (int)sizeof(uint16_t);
        };
        auto j = simple_scene("ffv1", {{"pixelFormat", "yuv420p10le"}}, "matroska");
        j["nodes"][0]["data"] = {{"colorSpace", "bt2020nc"}, {"colorPrimaries", "bt2020"}, {"colorTransfer", "smpte2084"}, {"colorRange", "tv"}};
        auto out = out_path(std::string("hdr-colours-") + (pix == RK_PIX_BGRA16 ? "16" : "f32") + ".mkv");
        auto r = encode(j, out, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        std::string raw = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + out + "\" -frames:v 1 -f rawvideo -pix_fmt yuv420p10le -");
        const size_t ys = (size_t)kW * kH, cs = (size_t)(kW / 2) * (kH / 2);
        REQUIRE(raw.size() >= (ys + 2 * cs) * 2);
        std::vector<uint16_t> yuv(ys + 2 * cs);
        std::memcpy(yuv.data(), raw.data(), yuv.size() * 2);
        for (int b = 0; b < 4; ++b) {
            const Rgb& c = bands[b];
            const double y = kr * c.r + kg * c.g + kb * c.b;
            const double want[3] = {64 + 876 * y, 512 + 896 * (c.b - y) / (2 * (1 - kb)), 512 + 896 * (c.r - y) / (2 * (1 - kr))};
            const int got[3] = {band_value(yuv.data(), kW, kH, b), band_value(yuv.data() + ys, kW / 2, kH / 2, b),
                                band_value(yuv.data() + ys + cs, kW / 2, kH / 2, b)};
            MESSAGE(name << ": band " << b << " Y/Cb/Cr " << got[0] << "/" << got[1] << "/" << got[2] << " (want " << want[0] << "/"
                          << want[1] << "/" << want[2] << ")");
            for (int i = 0; i < 3; ++i) {
                CAPTURE(b);
                CAPTURE(i);
                CHECK(std::abs(got[i] - want[i]) <= 1.0);
            }
        }
    }
}
