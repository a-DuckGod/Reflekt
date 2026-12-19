// End-to-end: synthetic host frames -> C ABI -> real FFmpeg encode -> ffprobe.
#include "helpers.h"

#include <doctest/doctest.h>

#ifdef _WIN32
#include <winsock2.h>  // before windows.h
#include <windows.h>
#include <objbase.h>
using socklen_t = int;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
inline int closesocket(SOCKET s) { return s >= 0 ? close(s) : 0; }
struct WSADATA {};
inline int WSAStartup(int, WSADATA*) { return 0; }
inline int WSACleanup() { return 0; }
#define MAKEWORD(a, b) 0
#endif

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

using namespace th;
namespace fs = std::filesystem;

namespace {
const json& stream(const json& probe, size_t i) {
    static const json empty = json::object();
    if (!probe.contains("streams") || probe["streams"].size() <= i) return empty;
    return probe["streams"][i];
}
long long frames_of(const json& st) {
    return st.contains("nb_read_frames") ? std::stoll(st["nb_read_frames"].get<std::string>()) : -1;
}
bool exists(const std::string& p) { return fs::exists(fs::path(std::u8string(p.begin(), p.end()))); }
}  // namespace

TEST_CASE("libx264 + AAC in MP4: frame count, format, colour tags, audio") {
    auto out = out_path("x264.mp4");
    auto r = encode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"crf", "23"}}}}, "mp4", "aac"), out);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto p = ffprobe(out);
    auto& v = stream(p, 0);
    CHECK(v["codec_name"] == "h264");
    CHECK(v["pix_fmt"] == "yuv420p");
    CHECK(v["width"] == 320);
    CHECK(frames_of(v) == 30);
    CHECK(v["color_space"] == "bt709");
    CHECK(v["color_range"] == "tv");
    CHECK(v["color_primaries"] == "bt709");
    auto& a = stream(p, 1);
    CHECK(a["codec_name"] == "aac");
    CHECK(a["sample_rate"] == "48000");
    CHECK(a["channel_layout"] == "stereo");
}

TEST_CASE("a size target keeps the file at or just under it") {
    // Grain makes the frames hard to compress, so the encoder spends the whole budget and the
    // test shows the size lands under the target, not just that a simple picture came out small.
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.4}}}, {"options", {{"preset", "ultrafast"}}}}, "mp4", "aac",
                          {{"global", {{"bitrate", "96k"}}}});
    json& vin = j["nodes"][0];
    REQUIRE(vin["id"] == "vin");
    node(j, "grain", "filter", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "40"}, {"allf", "t+u"}}}});
    for (auto& l : j["links"])
        if (l["from"]["node"] == "vin") l["to"]["node"] = "grain";
    link(j, "grain", "venc");
    EncodeOpts o;
    o.frames = 300;  // 10 s at 30 fps: 0.4 MB leaves about 207 kb/s of video beside 96 kb/s of audio
    auto out = out_path("target-size.mp4");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const auto size = (long long)fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
    MESSAGE("size " << size << " bytes for a 400000-byte target");
    CHECK(size <= 400000);
    CHECK(size >= 300000);  // the budget was used, not thrown away
}

TEST_CASE("two video streams with size limits in one file: the smaller limit holds for the file") {
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.5}}}, {"options", {{"preset", "ultrafast"}}}}, "matroska");
    node(j, "grain", "filter", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "40"}, {"allf", "t+u"}}}});
    for (auto& l : j["links"])
        if (l["from"]["node"] == "vin") l["to"]["node"] = "grain";
    link(j, "grain", "venc");
    node(j, "venc2", "encoder", {{"encoder", "libx264"}, {"media", "video"}, {"global", {{"targetSizeMB", 5}}}, {"options", {{"preset", "ultrafast"}}}});
    link(j, "grain", "venc2");
    link(j, "venc2", "mux", "in1");
    EncodeOpts o;
    o.frames = 300;  // 10 s: each stream gets half of what 0.5 MB leaves, not half of 5 MB
    auto out = out_path("target-size-two-videos.mkv");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const auto size = (long long)fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
    MESSAGE("size " << size << " bytes for the smaller limit, 500000 bytes");
    CHECK(size <= 500000);
    CHECK(size >= 325000);  // x264's one-pass average keeps well inside its ceiling here
}

namespace {
// 10 s of grain at 320x180 with x264 at crf 18, optionally with a size target.
long long crf_size(const std::string& name, double target_mb) {
    json g = json::object();
    if (target_mb > 0) g["targetSizeMB"] = target_mb;
    auto j = simple_scene("libx264", {{"global", g}, {"options", {{"preset", "ultrafast"}, {"crf", "18"}}}}, "matroska");
    node(j, "grain", "filter", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "40"}, {"allf", "t+u"}}}});
    for (auto& l : j["links"])
        if (l["from"]["node"] == "vin") l["to"]["node"] = "grain";
    link(j, "grain", "venc");
    EncodeOpts o;
    o.frames = 300;
    const auto out = out_path(name);
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    return (long long)fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
}
}  // namespace

TEST_CASE("a size target is a ceiling: constant quality stays, never above the target or the quality-only size") {
    const long long free = crf_size("cap-crf-free.mkv", 0);
    MESSAGE("crf 18 alone: " << free << " bytes");
    // A target far above what the quality needs changes nothing: not a larger file (the old
    // behaviour turned the target into the bitrate, so the file grew to fill it).
    const long long roomy = crf_size("cap-crf-roomy.mkv", free * 4 / 1e6);
    MESSAGE("with a target 4x that: " << roomy << " bytes");
    CHECK(roomy <= free + free / 50);
    // A target below what the quality needs holds the file under it (the old behaviour let
    // crf override the target entirely).
    const double tight_mb = free / 3 / 1e6;
    const long long tight = crf_size("cap-crf-tight.mkv", tight_mb);
    MESSAGE("with a target of a third: " << tight << " bytes for " << (long long)(tight_mb * 1e6));
    CHECK(tight <= (long long)(tight_mb * 1e6));
    CHECK(tight >= (long long)(tight_mb * 1e6 * 0.75));
}

TEST_CASE("x264 steering respects the preset's maxrate and buffer even when the size target allows a peak") {
    // 0.5 MB over ten seconds gives a strict ceiling around 350 kb/s, but
    // steering starts around 460 kb/s. The preset allows only 360 kb/s.
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.5}, {"maxrate", "360k"}, {"bufsize", "60k"}}},
                                      {"options", {{"preset", "ultrafast"}, {"crf", "18"}}}}, "matroska");
    node(j, "grain", "filter", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "40"}, {"allf", "t+u"}}}});
    j["links"][0]["to"]["node"] = "grain";
    link(j, "grain", "venc");
    EncodeOpts o;
    o.frames = 300;
    const auto out = out_path("cap-crf-maxrate.mkv");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const auto size = fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
    CHECK(size <= (360000 * 10 + 60000) / 8 + 8192);  // packets plus MKV overhead
}

TEST_CASE("size targets reject an unrepresentable rate or a finished file over budget") {
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 1e300}}}}, "matroska");
    const auto out = out_path("target-impossible.mkv");
    auto r = encode(j, out);
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find("too large") != std::string::npos);

    j["nodes"][1]["data"]["global"]["targetSizeMB"] = 0.25;
    j["nodes"][2]["data"]["options"] = {{"reserve_index_space", "300000"}};
    r = encode(j, out);
    REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
    CHECK(r.finish == RK_E_IO);
    CHECK(r.error.find("size target") != std::string::npos);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(out.begin(), out.end()))));
}

TEST_CASE("a size target without the export's length falls back to the scene's bitrate, or explains") {
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 1}}}, {"options", {{"preset", "ultrafast"}}}}, "mp4");
    // total_frames 0: the host doesn't know the length (encode() passes frames as total_frames)
    rk_scene* s = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_OK);
    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = 320;
    vi.height = 180;
    vi.par_num = vi.par_den = 1;
    vi.fps_num = 30;
    vi.fps_den = 1;
    vi.timebase_num = 1;
    vi.timebase_den = 30;
    vi.pixel_format = RK_PIX_BGRA8;
    vi.total_frames = 0;
    auto out = out_path("target-size-no-length.mp4");
    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = s;
    d.host_output_path = out.c_str();
    d.video = &vi;
    rk_export* ex = nullptr;
    const rk_result r = rk_export_begin(ctx(), &d, &ex);
    CHECK(r != RK_OK);
    if (ex) CHECK(std::string(rk_export_last_error(ex)).find("length of the export") != std::string::npos);
    rk_export_destroy(ex);
    rk_scene_destroy(s);

    // With a bitrate of its own the scene still exports, at that bitrate.
    j["nodes"][1]["data"]["global"]["bitrate"] = "500k";
    REQUIRE(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_OK);
    d.scene = s;
    ex = nullptr;
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_OK);
    if (ex) rk_export_cancel(ex);
    rk_export_finish(ex);
    rk_export_destroy(ex);
    rk_scene_destroy(s);
}

TEST_CASE("loudnorm brings the sound to its target, back at the encoder's sample rate") {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "flac");
    node(j, "loud", "filter", {{"filter", "loudnorm"}, {"media", "audio"}, {"options", {{"I", "-16"}, {"TP", "-1"}, {"LRA", "11"}}}});
    for (auto& l : j["links"])
        if (l["from"]["node"] == "ain") l["to"]["node"] = "loud";
    link(j, "loud", "aenc");
    EncodeOpts o;
    o.frames = 300;  // 10 s: loudnorm measures in 3-second windows
    auto out = out_path("loudnorm.mkv");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const std::string m = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + out +
                              "\" -map 0:a -af ebur128=metadata=1,ametadata=mode=print:key=lavfi.r128.I:file=- -f null -");
    const auto at = m.rfind("lavfi.r128.I=");
    REQUIRE(at != std::string::npos);
    const double lufs = std::stod(m.substr(at + 13));
    MESSAGE("integrated loudness " << lufs << " LUFS for a -16 target");
    CHECK(lufs > -17.5);
    CHECK(lufs < -14.5);
    CHECK(ffprobe(out)["streams"][1]["sample_rate"] == "48000");  // loudnorm works at 192 kHz inside
}

TEST_CASE("same scene + same frames => identical encoded packets (host parity basis)") {
    // Matroska stamps random UIDs into every file, so compare the packets, not the file.
    // x264 runs without its assembly ("no-asm"). On a processor with AVX-512, x264's
    // AVX-512 code depends on memory nobody wrote, so the same frames encode slightly
    // differently from run to run: one CI run in about 85 failed here on Windows, and on
    // a Linux PC with AVX-512, 7 encodes in 11 differed. Reflekt's frames were byte for
    // byte the same each time, and with glibc filling new memory (MALLOC_PERTURB_) or x264
    // held to AVX2, every encode matched. This test checks Reflekt's side, so it keeps
    // x264's own variation out.
    auto s = simple_scene("libx264", {{"options", {{"preset", "veryfast"}, {"x264-params", "no-asm=1"}}}, {"global", {{"threads", 1}}}},
                          "matroska", "flac");
    auto a = out_path("det-a.mkv"), b = out_path("det-b.mkv");
    REQUIRE(encode(s, a).finish == RK_OK);
    REQUIRE(encode(s, b).finish == RK_OK);
    auto ha = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + a + "\" -map 0 -c copy -f framemd5 -");
    auto hb = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + b + "\" -map 0 -c copy -f framemd5 -");
    CHECK(ha.size() > 100);
    CHECK(ha == hb);
    // With +bitexact the whole file is reproducible too.
    s["nodes"][2]["data"]["options"] = {{"fflags", "+bitexact"}};
    REQUIRE(encode(s, a).finish == RK_OK);
    REQUIRE(encode(s, b).finish == RK_OK);
    CHECK(md5_file(a) == md5_file(b));
}

TEST_CASE("ProRes 422 HQ + PCM 24-bit in MOV") {
    auto out = out_path("prores.mov");
    auto r = encode(simple_scene("prores_ks", {{"options", {{"profile", "3"}}}, {"pixelFormat", "yuv422p10le"}}, "mov", "pcm_s24le"), out);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto p = ffprobe(out);
    CHECK(stream(p, 0)["codec_name"] == "prores");
    CHECK(stream(p, 0)["profile"] == "HQ");
    CHECK(stream(p, 0)["pix_fmt"] == "yuv422p10le");
    CHECK(stream(p, 1)["codec_name"] == "pcm_s24le");
}

TEST_CASE("FFV1 is lossless: decoded frames match the synthetic input exactly") {
    auto out = out_path("ffv1.mkv");
    EncodeOpts o;
    o.pix = RK_PIX_YUV420P8;
    o.audio_layout = "";
    o.frames = 10;
    auto r = encode(simple_scene("ffv1", {{"global", {{"slices", 4}}}, {"options", {{"level", "3"}, {"slicecrc", "1"}}}}, "matroska"), out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    // Encode the same input losslessly to raw and compare decoded hashes.
    auto raw = out_path("ffv1-ref.nut");
    auto r2 = encode(simple_scene("rawvideo", {{"pixelFormat", "yuv420p"}}, "nut"), raw, o);
    REQUIRE_MESSAGE(r2.finish == RK_OK, r2.error);
    auto h1 = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + out + "\" -f md5 -");
    auto h2 = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + raw + "\" -f md5 -");
    CHECK(h1.starts_with("MD5="));
    CHECK(h1 == h2);
}

TEST_CASE("three host audio tracks -> three audio streams; unconnected & missing tracks add nothing") {
    auto j = scene("multi-audio");
    node(j, "vin", "input.video", json::object());
    node(j, "venc", "encoder", {{"encoder", "libx264"}, {"media", "video"}, {"options", {{"preset", "ultrafast"}}}});
    node(j, "mux", "muxer", {{"format", "matroska"}});
    node(j, "out", "output.file", json::object());
    link(j, "vin", "venc");
    link(j, "venc", "mux", "in0");
    link(j, "mux", "out");
    const char* langs[] = {"eng", "tur", "deu"};
    for (int t = 0; t < 3; ++t) {
        std::string in = "a" + std::to_string(t), enc = "e" + std::to_string(t);
        node(j, in, "input.audio", {{"tracks", json::array({t})}, {"language", langs[t]}});
        node(j, enc, "encoder", {{"encoder", "aac"}, {"media", "audio"}});
        link(j, in, enc);
        link(j, enc, "mux", "in" + std::to_string(t + 1));
    }
    // Track 7 is not provided by the host (e.g. disabled in Premiere): no stream.
    node(j, "a7", "input.audio", {{"tracks", json::array({7})}});
    node(j, "e7", "encoder", {{"encoder", "aac"}, {"media", "audio"}});
    link(j, "a7", "e7");
    link(j, "e7", "mux", "in9");
    // Not connected at all: ignored.
    node(j, "spare", "input.audio", {{"tracks", "mix"}});

    EncodeOpts o;
    o.audio_tracks = 3;
    auto out = out_path("multi.mkv");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto p = ffprobe(out);
    REQUIRE(p["streams"].size() == 4);
    for (int t = 0; t < 3; ++t) CHECK(stream(p, t + 1)["tags"]["language"] == langs[t]);
}

TEST_CASE("5.1 audio, and the 5.1 / 5.1(side) relabel on the input node") {
    EncodeOpts o;
    o.audio_layout = "5.1";
    auto out = out_path("51.mp4");
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "mp4", "aac");
    REQUIRE(encode(j, out, o).finish == RK_OK);
    CHECK(stream(ffprobe(out), 1)["channel_layout"] == "5.1");

    auto out2 = out_path("51side.mkv");
    auto j2 = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "flac");
    for (auto& n : j2["nodes"]) if (n["id"] == "ain") n["data"]["layout51"] = "5.1(side)";
    auto r = encode(j2, out2, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(stream(ffprobe(out2), 1)["channel_layout"] == "5.1(side)");
}

TEST_CASE("chapters from host markers") {
    EncodeOpts o;
    o.chapters = 3;
    auto out = out_path("chapters.mkv");
    REQUIRE(encode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska"), out, o).finish == RK_OK);
    auto p = ffprobe(out);
    REQUIRE(p["chapters"].size() == 3);
    CHECK(p["chapters"][1]["tags"]["title"] == "Ch2");
}

TEST_CASE("one encode, two files (fan-out to two muxers)") {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    node(j, "mux2", "muxer", {{"format", "mp4"}});
    node(j, "out2", "output.file", {{"filename", "{host_dir}/{host_name}-copy.mp4"}});
    link(j, "venc", "mux2", "in0");
    link(j, "mux2", "out2");
    auto out = out_path("fan.mkv");
    auto r = encode(j, out, {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(frames_of(stream(ffprobe(out), 0)) == 30);
    CHECK(frames_of(stream(ffprobe(out_path("fan-copy.mp4")), 0)) == 30);
}

TEST_CASE("two outputs resolving to the same file are refused") {
    auto j = simple_scene("libx264", json::object(), "matroska");
    node(j, "out2", "output.file", json::object());
    link(j, "mux", "out2");
    auto r = encode(j, out_path("dup.mkv"), {});
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find("same file") != std::string::npos);
    j["nodes"].back()["data"]["filename"] = "{host_dir}/./dup.mkv";
    approve(j);
    r = encode(j, out_path("dup.mkv"), {});
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find("same file") != std::string::npos);
}

TEST_CASE("HDR10: PQ/BT.2020 tags, mastering display and MaxCLL reach the file") {
    auto j = simple_scene("libx265", {{"pixelFormat", "yuv420p10le"}, {"options", {{"preset", "ultrafast"}}},
                                      {"sideData", {{"masteringDisplay", {{"r", {0.708, 0.292}}, {"g", {0.170, 0.797}}, {"b", {0.131, 0.046}},
                                                                          {"whitePoint", {0.3127, 0.3290}}, {"minLuminance", 0.0001}, {"maxLuminance", 1000}}},
                                                    {"contentLight", {{"maxCLL", 1000}, {"maxFALL", 400}}}}}},
                          "matroska");
    j["nodes"][0]["data"] = {{"colorSpace", "bt2020nc"}, {"colorPrimaries", "bt2020"}, {"colorTransfer", "smpte2084"}, {"colorRange", "tv"}};
    EncodeOpts o;
    o.pix = RK_PIX_P010;
    o.audio_layout = "";
    auto out = out_path("hdr10.mkv");
    auto r = encode(j, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto probe = ffprobe(out);
    auto& v = stream(probe, 0);
    CHECK(v["color_transfer"] == "smpte2084");
    CHECK(v["color_primaries"] == "bt2020");
    CHECK(v["color_space"] == "bt2020nc");
    CHECK(v["pix_fmt"] == "yuv420p10le");
    bool md = false, cll = false;
    if (v.contains("side_data_list"))
        for (auto& sd : v["side_data_list"]) {
            md |= sd["side_data_type"] == "Mastering display metadata";
            if (sd["side_data_type"] == "Content light level metadata") cll = sd["max_content"] == 1000 && sd["max_average"] == 400;
        }
    CHECK(md);
    CHECK(cll);
}

TEST_CASE("float and 16-bit host frames convert correctly") {
    for (auto pix : {RK_PIX_BGRA16, RK_PIX_BGRA32F, RK_PIX_VUYA8, RK_PIX_VUYA32F, RK_PIX_YUV420P10}) {
        CAPTURE((int)pix);
        EncodeOpts o;
        o.pix = pix;
        o.audio_layout = "";
        o.frames = 5;
        auto out = out_path("pix-" + std::to_string((int)pix) + ".mkv");
        auto r = encode(simple_scene("ffv1", {{"pixelFormat", "yuv444p16le"}}, "matroska"), out, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        CHECK(frames_of(stream(ffprobe(out), 0)) == 5);
    }
}

TEST_CASE("interlaced TFF reaches the encoder") {
    EncodeOpts o;
    o.field = RK_FIELD_TFF;
    o.width = 720;
    o.height = 576;
    o.fps_num = 25;
    auto out = out_path("interlaced.ts");
    auto r = encode(simple_scene("mpeg2video", {{"global", {{"bitrate", "8M"}}}}, "mpegts", "mp2"), out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(stream(ffprobe(out), 0)["field_order"] == "tt");
}

TEST_CASE("filters run: scale + hqdn3d") {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    node(j, "scale", "filter", {{"filter", "scale"}, {"media", "video"}, {"options", {{"w", "160"}, {"h", "90"}}}});
    node(j, "dn", "filter", {{"filter", "hqdn3d"}, {"media", "video"}, {"raw", "4:3:6:4.5"}});
    j["links"][0]["to"]["node"] = "scale";
    link(j, "scale", "dn");
    link(j, "dn", "venc");
    auto out = out_path("filters.mkv");
    auto r = encode(j, out, {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(r.filtergraph.find("scale=w=160:h=90,hqdn3d=4:3:6:4.5") != std::string::npos);
    CHECK(stream(ffprobe(out), 0)["width"] == 160);
}

TEST_CASE("animated GIF") {
    EncodeOpts o;
    o.audio_layout = "";
    o.frames = 10;
    auto out = out_path("anim.gif");
    auto r = encode(simple_scene("gif", json::object(), "gif"), out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(stream(ffprobe(out), 0)["codec_name"] == "gif");
}

TEST_CASE("cancel stops quickly and removes the partial file") {
    EncodeOpts o;
    o.frames = 300;
    o.cancel_after = 10;
    auto out = out_path("cancelled.mkv");
    auto r = encode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac"), out, o);
    CHECK(r.finish == RK_E_CANCELLED);
    CHECK_FALSE(exists(out));
}

// M5 saw the first 0.25 s of audio differ slightly in the export after a cancelled one, in
// Media Encoder. Everything Reflekt keeps from one export to the next lives in the shared
// rk_context (the plug-in creates it once per process and keeps nothing else between jobs),
// so this runs the same job before and after cancelled ones on one context and compares the
// AAC packets and the decoded sound bit for bit.
TEST_CASE("a cancelled export leaves nothing behind that changes the next export's audio") {
    const auto j = simple_scene("ffv1", json::object(), "matroska", "aac", {{"global", {{"bitrate", "320k"}}}});
    auto audio_md5 = [](const std::string& file, bool decoded) {
        return run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + file + "\" -map 0:a " + (decoded ? "-c:a pcm_f32le" : "-c:a copy") +
                   " -f md5 -");
    };
    EncodeOpts o;
    o.frames = 60;  // 2 s, eight of Premiere's quarter-second audio calls
    const auto ref = out_path("after-cancel-ref.mkv");
    auto r = encode(j, ref, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const std::string ref_packets = audio_md5(ref, false), ref_pcm = audio_md5(ref, true);
    REQUIRE(ref_packets.find("MD5=") != std::string::npos);
    REQUIRE(ref_pcm.find("MD5=") != std::string::npos);

    for (int cancel_at : {4, 23, 41}) {  // cancels at different points, as in M5
        CAPTURE(cancel_at);
        EncodeOpts c = o;
        c.cancel_after = cancel_at;
        CHECK(encode(j, out_path("after-cancel-cancelled.mkv"), c).finish == RK_E_CANCELLED);
        const auto next = out_path("after-cancel-" + std::to_string(cancel_at) + ".mkv");
        r = encode(j, next, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        CHECK(audio_md5(next, false) == ref_packets);
        CHECK(audio_md5(next, true) == ref_pcm);
    }
}

TEST_CASE("an encoder error fails the export and removes the partial file") {
    // libx264 refuses an unknown preset at open time.
    auto out = out_path("bad.mkv");
    auto r = encode(simple_scene("libx264", {{"options", {{"preset", "no-such-preset"}}}}, "matroska"), out, {});
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find("libx264") != std::string::npos);
    CHECK_FALSE(exists(out));
}

TEST_CASE("Scene Test mode: encode to null output") {
    EncodeOpts o;
    o.flags = RK_EXPORT_NULL_OUTPUT;
    auto out = out_path("never-written.mp4");
    auto r = encode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "mp4", "aac"), out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(r.frames == 30);
    CHECK_FALSE(exists(out));
}

TEST_CASE("NVENC HEVC 10-bit (skipped when no usable NVIDIA GPU)") {
    if (!usable_encoder("hevc_nvenc")) {
        MESSAGE("hevc_nvenc not usable here; skipped");
        return;
    }
    EncodeOpts o;
    o.width = 1280;
    o.height = 720;
    o.frames = 60;
    auto out = out_path("nvenc.mp4");
    auto r = encode(simple_scene("hevc_nvenc", {{"pixelFormat", "p010le"}, {"options", {{"preset", "p5"}, {"rc", "vbr"}, {"cq", "21"}}}}, "mp4", "aac"), out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto probe = ffprobe(out);
    auto& v = stream(probe, 0);
    CHECK(v["codec_name"] == "hevc");
    CHECK(v["profile"] == "Main 10");
    CHECK(frames_of(v) == 60);
}

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("h264_mf leaves an STA host thread's COM apartment intact (skipped when h264_mf isn't usable)") {
    if (!usable_encoder("h264_mf")) {
        MESSAGE("h264_mf not usable here; skipped");
        return;
    }
    // Like Premiere's export thread: an STA thread drives the whole export. Media
    // Foundation encoders init/uninit COM on the thread that opens/frees them.
    HRESULT first = E_FAIL, after = E_FAIL;
    EncodeResult r;
    auto out = out_path("mf-sta.mp4");
    std::thread([&] {
        first = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        r = encode(simple_scene("h264_mf", json::object(), "mp4", "aac"), out);
        after = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(after)) CoUninitialize();
        if (SUCCEEDED(first)) CoUninitialize();
    }).join();
    REQUIRE(first == S_OK);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(frames_of(stream(ffprobe(out), 0)) == 30);
    CHECK(after != RPC_E_CHANGED_MODE);
    CHECK(after != S_OK);
    CHECK(after == S_FALSE);
}
#endif  // _WIN32

TEST_CASE("network output: a local TCP receiver gets every frame, alongside the file") {
    const std::string port = "19431";
    auto received = out_path("net-received.ts");
    std::error_code ec;
    fs::remove(fs::path(std::u8string(received.begin(), received.end())), ec);
    // FFmpeg as the server; Reflekt connects to it as a client.
    std::thread receiver([&] {
        run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y -f mpegts -i \"tcp://127.0.0.1:" + port + "?listen=1&listen_timeout=15000\" -c copy \"" +
            received + "\"");
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac");
    node(j, "mux2", "muxer", {{"format", "mpegts"}});
    node(j, "net", "output.network", {{"url", "tcp://127.0.0.1:" + port}, {"failExportOnError", true}});
    link(j, "venc", "mux2", "in0");
    link(j, "aenc", "mux2", "in1");
    link(j, "mux2", "net");
    approve(j);
    auto out = out_path("net-file.mkv");
    auto r = encode(j, out, {});
    receiver.join();
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(frames_of(stream(ffprobe(out), 0)) == 30);
    auto p = ffprobe(received);
    CHECK(frames_of(stream(p, 0)) == 30);
    CHECK(p["streams"].size() == 2);
}

TEST_CASE("network output that can't connect: non-fatal is skipped, fatal fails the export") {
    auto make = [](bool fatal) {
        auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
        node(j, "mux2", "muxer", {{"format", "mpegts"}});
        node(j, "net", "output.network", {{"url", "tcp://127.0.0.1:1"}, {"failExportOnError", fatal}});  // nothing listens on port 1
        link(j, "venc", "mux2", "in0");
        link(j, "mux2", "net");
        approve(j);
        return j;
    };
    auto out = out_path("net-skip.mkv");
    auto r = encode(make(false), out, {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(frames_of(stream(ffprobe(out), 0)) == 30);

    auto out2 = out_path("net-fatal.mkv");
    auto r2 = encode(make(true), out2, {});
    CHECK(r2.begin != RK_OK);
    CHECK(r2.error.find("tcp://127.0.0.1:1") != std::string::npos);
    CHECK_FALSE(exists(out2));  // partial file removed
}

TEST_CASE("network output whose server stops reading doesn't hold up the export") {
    // A server that accepts and then never reads: once the socket buffers fill,
    // every write to it blocks.
    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    REQUIRE(bind(ls, (sockaddr*)&addr, sizeof addr) == 0);
    socklen_t len = sizeof addr;
    getsockname(ls, (sockaddr*)&addr, &len);
    listen(ls, 1);
    int rcvbuf = 4096;
    SOCKET conn = INVALID_SOCKET;
    std::thread acceptor([&] {
        conn = accept(ls, nullptr, nullptr);
        setsockopt(conn, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof rcvbuf);
    });

    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"crf", "0"}}}}, "matroska");
    node(j, "mux2", "muxer", {{"format", "mpegts"}});
    node(j, "net", "output.network",
         {{"url", "tcp://127.0.0.1:" + std::to_string(ntohs(addr.sin_port))}, {"protocolOptions", {{"rw_timeout", "2000000"}}}});
    link(j, "venc", "mux2", "in0");
    link(j, "mux2", "net");
    approve(j);
    auto out = out_path("net-stalled.mkv");
    EncodeOpts o;
    o.width = 1280;
    o.height = 720;
    o.frames = 120;  // lossless 720p: far more than the socket buffers hold
    auto t0 = std::chrono::steady_clock::now();
    auto r = encode(j, out, o);
    auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    acceptor.join();
    closesocket(conn);
    closesocket(ls);
    WSACleanup();
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(frames_of(stream(ffprobe(out), 0)) == 120);
    MESSAGE("export with a stalled network output took " << secs << " s");
    CHECK(secs < 15);  // bounded by the 2 s I/O timeout, not by the server
}

TEST_CASE("network output that must not fail, whose server stops reading: the export fails, it doesn't hang") {
    // Small lossless frames: the encoder fills the 1500-packet send queue long before the
    // 3 s I/O timeout gives up on the stalled server. The writer then failed the export but
    // left the encoder waiting for room in that queue, and export_finish waited forever.
    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    REQUIRE(bind(ls, (sockaddr*)&addr, sizeof addr) == 0);
    socklen_t len = sizeof addr;
    getsockname(ls, (sockaddr*)&addr, &len);
    listen(ls, 1);
    SOCKET conn = INVALID_SOCKET;
    std::thread acceptor([&] {
        conn = accept(ls, nullptr, nullptr);
        int rcvbuf = 4096;
        setsockopt(conn, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof rcvbuf);
    });

    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"crf", "0"}}}}, "matroska");
    node(j, "mux2", "muxer", {{"format", "mpegts"}});
    node(j, "net", "output.network",
         {{"url", "tcp://127.0.0.1:" + std::to_string(ntohs(addr.sin_port))},
          {"failExportOnError", true},
          // As fast as it encodes: the server's buffers fill in moments, not minutes.
          {"realtime", false},
          {"protocolOptions", {{"rw_timeout", "3000000"}}}});
    link(j, "venc", "mux2", "in0");
    link(j, "mux2", "net");
    approve(j);
    auto out = out_path("net-stalled-fatal.mkv");
    EncodeOpts o;
    o.width = 128;
    o.height = 72;
    o.frames = 30000;
    o.audio_layout = "";
    auto t0 = std::chrono::steady_clock::now();
    auto job = std::async(std::launch::async, [&] { return encode(j, out, o); });
    if (job.wait_for(std::chrono::seconds(90)) != std::future_status::ready) {
        fprintf(stderr, "FAILED: the export with a failed network output hung in export_finish\n");
        fflush(stderr);
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), 3);  // the hung worker can't be joined
#else
        _exit(3);
#endif
    }
    auto r = job.get();
    auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    acceptor.join();
    closesocket(conn);
    closesocket(ls);
    WSACleanup();
    CHECK(r.begin == RK_OK);
    CHECK(r.finish == RK_E_IO);
    CHECK(r.error.find("tcp://127.0.0.1") != std::string::npos);
    CHECK_FALSE(exists(out));  // partial file removed
    MESSAGE("failed export with a stalled fatal network output took " << secs << " s");
    CHECK(secs < 30);
}

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("post-process runs only when approved, with the result's tokens") {
    auto marker = out_path("pp-marker.txt");
    auto marker_path = fs::path(std::u8string(marker.begin(), marker.end()));
    std::error_code ec;
    fs::remove(marker_path, ec);
    const std::string cmd = "cmd.exe /c echo {output_name}^|{frames}^|{size_bytes}^|{scene}> \"" + marker + "\"";
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    node(j, "pp", "postprocess", {{"command", cmd}, {"waitForExit", true}});
    auto out = out_path("pp.mkv");

    // Not approved: validation says so and the export succeeds without running it.
    REQUIRE(rk_store_set_command_trusted(ctx(), cmd.c_str(), "", 0) == RK_OK);
    CHECK(has_finding(findings(j), "W_POSTPROCESS_UNTRUSTED", "warning"));
    auto r = encode(j, out, {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK_FALSE(fs::exists(marker_path));

    // Approved: it runs after the file is complete.
    REQUIRE(rk_store_set_command_trusted(ctx(), cmd.c_str(), "", 1) == RK_OK);
    CHECK(rk_store_is_command_trusted(ctx(), cmd.c_str(), "") == 1);
    CHECK_FALSE(has_finding(findings(j), "W_POSTPROCESS_UNTRUSTED"));
    r = encode(j, out, {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    REQUIRE(fs::exists(marker_path));
    std::string text = th::run("cmd.exe /c type \"" + marker + "\"");
    auto size = fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
    // The scene name has spaces and {scene} isn't quoted in the command: it's passed as one
    // quoted argument, which echo prints with its quotes.
    CHECK(text.find("pp.mkv|30|" + std::to_string(size) + "|" + '\"' + j["name"].get<std::string>() + '\"') != std::string::npos);
    rk_store_set_command_trusted(ctx(), cmd.c_str(), "", 0);
}
#endif  // _WIN32

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("FFmpeg is loaded from Reflekt's folder, not from another FFmpeg on PATH") {
    std::string dir = json::parse(rk_context_system_info_json(ctx()))["ffmpeg"]["dir"];
    CHECK(dir.find("ffmpeg") != std::string::npos);
    wchar_t path[MAX_PATH];
    for (const wchar_t* m : {L"rkcodec-62.dll", L"rkutil-60.dll", L"rkformat-62.dll"}) {
        HMODULE h = GetModuleHandleW(m);
        REQUIRE(h);
        GetModuleFileNameW(h, path, MAX_PATH);
        std::wstring p = path;
        CHECK_MESSAGE(p.find(L"Program Files") == std::wstring::npos, "loaded a foreign FFmpeg");
    }
}
#endif  // _WIN32

TEST_CASE("bad host settings give a readable reason (not an empty error)") {
    EncodeOpts o;
    o.sample_rate = 0;  // what the M2 sample-rate bug produced
    auto r = encode(simple_scene("libx264", json::object(), "matroska", "aac"), out_path("bad-rate.mkv"), o);
    CHECK(r.begin == RK_E_INVALID_ARG);
    CHECK(r.error.find("audio settings") != std::string::npos);
}

// ---- built-in presets on every PC (see test_library.cpp for the choices themselves) ----

namespace {
// A library preset with its scale filters brought down to 360 lines: the encoder settings are
// what is under test here, and 4K frames would only make CI slow.
json at_360p(json s) {
    for (auto& n : s["nodes"])
        if (n["type"] == "filter" && n["data"]["filter"] == "scale") n["data"]["options"] = {{"w", "-2"}, {"h", "360"}};
    return s;
}
json check_encodes(const std::string& file, const std::string& codec, const std::string& pix_fmt, const std::string& audio = "stereo") {
    CAPTURE(file);
    auto s = at_360p(library_scene(file));
    std::string ext = file.find("gameplay") != std::string::npos ? ".mkv" : ".mp4";
    auto out = out_path("lib-" + file.substr(0, file.size() - 5) + ext);
    EncodeOpts o;
    o.frames = 8;
    o.audio_layout = audio;
    auto r = encode(s, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto p = ffprobe(out);
    auto& v = stream(p, 0);
    CHECK(v["codec_name"] == codec);
    CHECK(v["pix_fmt"] == pix_fmt);
    CHECK(frames_of(v) == 8);
    CHECK(stream(p, 1)["codec_type"] == "audio");
    return v;
}
bool has_side_data(const json& v, const std::string& type) {
    if (v.contains("side_data_list"))
        for (auto& sd : v["side_data_list"])
            if (sd["side_data_type"] == type) return true;
    return false;
}
}  // namespace

TEST_CASE("library: the SVT-AV1 presets encode on the processor") {
    check_encodes("youtube-1080p60-av1-svt.json", "av1", "yuv420p10le");
    check_encodes("youtube-4k60-av1-svt.json", "av1", "yuv420p10le");
}

TEST_CASE("library: the graphics-card presets encode on a PC without one, on the processor") {
    FakeHardware none;
    check_encodes("youtube-1080p60-nvenc-hevc.json", "hevc", "yuv420p10le");
    check_encodes("youtube-1080p60-nvenc-hevc-51.json", "hevc", "yuv420p10le", "5.1");
    // HDR survives the swap: HLG's tags, and PQ's tags and metadata.
    CHECK(check_encodes("youtube-1080p60-hlg-nvenc-hevc.json", "hevc", "yuv420p10le")["color_transfer"] == "arib-std-b67");
    auto pq = check_encodes("youtube-4k60-hdr10-nvenc-hevc.json", "hevc", "yuv420p10le");
    CHECK(pq["color_transfer"] == "smpte2084");
    CHECK(has_side_data(pq, "Mastering display metadata"));
    CHECK(has_side_data(pq, "Content light level metadata"));
    check_encodes("gameplay-archive-nvenc-hevc.json", "hevc", "yuv420p10le");
    check_encodes("twitch-archive-nvenc-h264.json", "h264", "yuv420p");
    check_encodes("discord-small-nvenc-h264.json", "h264", "yuv420p");
    check_encodes("shorts-vertical-nvenc-h264.json", "h264", "yuv420p");
    check_encodes("youtube-1080p60-av1-gpu.json", "av1", "yuv420p10le");
    check_encodes("youtube-4k60-av1-gpu.json", "av1", "yuv420p10le");
}

TEST_CASE("NVENC 4K, smallest-file preset: a size target is a ceiling (never over it, never above the quality-only size)") {
    if (!usable_encoder("hevc_nvenc")) {
        MESSAGE("hevc_nvenc not usable here; skipped");
        return;
    }
    // Quick mode's "smallest file" HEVC: p7, CQ 19 (quality 80), 10-bit, spatial + temporal AQ.
    const auto size_of = [](const std::string& name, double target_mb) {
        json g = {{"g", 120}, {"bf", 3}};
        if (target_mb > 0) g["targetSizeMB"] = target_mb;
        auto j = simple_scene("hevc_nvenc", {{"pixelFormat", "p010le"}, {"global", g},
                              {"options", {{"preset", "p7"}, {"rc", "vbr"}, {"cq", "19"}, {"spatial-aq", "1"}, {"temporal-aq", "1"}, {"profile", "main10"}}}},
                              "mp4", "aac", {{"global", {{"bitrate", "192k"}}}});
        node(j, "grain", "filter", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "24"}, {"allf", "t+u"}}}});
        for (auto& l : j["links"])
            if (l["from"]["node"] == "vin") l["to"]["node"] = "grain";
        link(j, "grain", "venc");
        EncodeOpts o;
        o.width = 3840;
        o.height = 2160;
        o.frames = 150;  // 5 s at 30 fps
        const auto out = out_path(name);
        auto r = encode(j, out, o);
        REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
        return (long long)fs::file_size(fs::path(std::u8string(out.begin(), out.end())));
    };
    const long long free = size_of("nvenc4k-free.mp4", 0);
    MESSAGE("CQ 19 alone: " << free << " bytes");
    const long long roomy = size_of("nvenc4k-roomy.mp4", free * 2 / 1e6);
    MESSAGE("target 2x that: " << roomy << " bytes");
    CHECK(roomy <= free + free / 20);  // not grown to fill the target
    for (int div : {3, 10}) {
        CAPTURE(div);
        const double mb = free / div / 1e6;
        const long long tight = size_of("nvenc4k-tight" + std::to_string(div) + ".mp4", mb);
        MESSAGE("target 1/" << div << " (" << (long long)(mb * 1e6) << " bytes): " << tight << " bytes, " << (100.0 * tight / (mb * 1e6)) << " %");
        CHECK(tight <= (long long)(mb * 1e6));
        CHECK(tight >= (long long)(mb * 1e6 * 0.6));
    }
}


namespace {
std::filesystem::path export_test_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
constexpr const char* good_export = "previous good export";
constexpr const char* different_export = "another export created while encoding";

void write_export_sentinel(const std::string& name, const std::string& contents) {
    std::ofstream f(export_test_path(name), std::ios::binary);
    f << contents;
    REQUIRE(f.good());
}

std::string export_sentinel(const std::string& name) {
    std::ifstream f(export_test_path(name), std::ios::binary);
    REQUIRE(f.good());
    return std::string(std::istreambuf_iterator<char>(f), {});
}

void check_no_export_stage() {
    for (const auto& entry : std::filesystem::directory_iterator(out_dir()))
        CHECK_FALSE(entry.path().filename().u8string().starts_with(u8".reflekt-"));
}
}  // namespace

TEST_CASE("publish guard: cancel preserves the old destination or leaves a new name absent") {
    auto scene = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    const auto prior = out_path("publish-cancel-prior.mkv"), missing = out_path("publish-cancel-missing.mkv");
    write_export_sentinel(prior, good_export);
    for (const auto& path : {prior, missing}) {
        EncodeOpts o;
        o.audio_layout = "";
        o.frames = 60;
        o.cancel_after = 5;
        bool saw_frame = false;
        o.frame = [&](const rk_stream_info&, int64_t, rk_video_frame&) {
            saw_frame = true;
            if (path == prior) CHECK(export_sentinel(path) == good_export);
            else CHECK_FALSE(fs::exists(export_test_path(path)));
        };
        auto r = encode(scene, path, o);
        REQUIRE_MESSAGE(r.finish == RK_E_CANCELLED, r.error);
        CHECK(saw_frame);
        if (path == prior) CHECK(export_sentinel(path) == good_export);
        else CHECK_FALSE(fs::exists(export_test_path(path)));
        check_no_export_stage();
    }
}

TEST_CASE("publish guard: existing destination survives size rejection and invalid mux startup") {
    auto scene = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.25}}}}, "matroska");
    scene["nodes"][2]["data"]["options"] = {{"reserve_index_space", "300000"}};
    const auto out = out_path("publish-oversized-prior.mkv");
    write_export_sentinel(out, good_export);
    auto r = encode(scene, out);
    REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
    CHECK(r.finish == RK_E_IO);
    CHECK(r.error.find("size target") != std::string::npos);
    CHECK(export_sentinel(out) == good_export);
    check_no_export_stage();
    scene["nodes"][2]["data"]["options"] = {{"cluster_time_limit", "invalid-time"}};
    r = encode(scene, out);
    CHECK(r.begin != RK_OK);
    CHECK(export_sentinel(out) == good_export);
    check_no_export_stage();
}

TEST_CASE("publish guard: do not replace a late newcomer or an edited old export") {
    const auto scene = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    for (bool exists : {false, true}) {
        const auto out = out_path(exists ? "publish-late-edit.mkv" : "publish-late-create.mkv");
        if (exists) write_export_sentinel(out, good_export);
        EncodeOpts o;
        o.audio_layout = "";
        o.frame = [&](const rk_stream_info&, int64_t i, rk_video_frame&) {
            if (i == 5) write_export_sentinel(out, different_export);
        };
        auto r = encode(scene, out, o);
        REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
        CHECK(r.finish == RK_E_IO);
        CHECK(r.error.find("changed during export") != std::string::npos);
        CHECK(export_sentinel(out) == different_export);
        check_no_export_stage();
    }
}

TEST_CASE("publish guard: success replaces previous output only after mux and fast-start finish") {
    auto scene = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "mp4");
    scene["nodes"][2]["data"]["options"] = {{"movflags", "+faststart"}};
    const auto out = out_path("publish-success.mp4");
    write_export_sentinel(out, good_export);
    EncodeOpts o;
    o.audio_layout = "";
    o.frame = [&](const rk_stream_info&, int64_t, rk_video_frame&) { CHECK(export_sentinel(out) == good_export); };
    auto r = encode(scene, out, o);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    const auto bytes = export_sentinel(out);
    REQUIRE(bytes.find("moov") != std::string::npos);
    REQUIRE(bytes.find("mdat") != std::string::npos);
    CHECK(bytes.find("moov") < bytes.find("mdat"));
    CHECK(ffprobe(out)["streams"][0]["codec_name"] == "h264");
    check_no_export_stage();
}

#ifdef _WIN32
TEST_CASE("publish guard: Windows sharing blocks replacement without touching the old file") {
    const auto scene = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    const auto out = out_path("publish-share-locked.mkv");
    write_export_sentinel(out, good_export);
    const auto path = export_test_path(out);
    HANDLE locked = INVALID_HANDLE_VALUE;
    EncodeOpts o;
    o.audio_layout = "";
    // Acquire the lock after preflight, while the encoder is writing the staged file.
    o.frame = [&](const rk_stream_info&, int64_t i, rk_video_frame&) {
        if (i == 0) locked = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    };
    auto r = encode(scene, out, o);
    REQUIRE(locked != INVALID_HANDLE_VALUE);
    CloseHandle(locked);
    CHECK(r.begin == RK_OK);
    CHECK(r.finish == RK_E_IO);
    CHECK(r.error.find("Cannot publish") != std::string::npos);
    CHECK(export_sentinel(out) == good_export);
    check_no_export_stage();
}
#endif
