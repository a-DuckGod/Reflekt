// M5 error-handling pass: every failure must give a readable reason, never crash,
// and never leave a partial file behind.
#include "helpers.h"

#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>

using namespace th;
namespace fs = std::filesystem;

namespace {
bool exists(const std::string& p) { return fs::exists(fs::path(std::u8string(p.begin(), p.end()))); }
json x264() { return simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac"); }
}  // namespace

TEST_CASE("errors: output folder that can't exist (no such drive)") {
    // Find a drive letter that isn't mounted.
    std::string drive;
    for (char c = 'Z'; c >= 'M' && drive.empty(); --c)
        if (!(GetLogicalDrives() & (1u << (c - 'A')))) drive = std::string(1, c);
    REQUIRE(!drive.empty());
    auto out = drive + ":\\reflekt\\out.mkv";
    auto r = encode(x264(), out, {});
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find(drive + ":") != std::string::npos);  // names the path
}

TEST_CASE("errors: output file held open by another program") {
    auto out = out_path("locked.mkv");
    auto w = fs::path(std::u8string(out.begin(), out.end()));
    HANDLE h = CreateFileW(w.c_str(), GENERIC_WRITE, 0 /* no sharing */, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    auto r = encode(x264(), out, {});
    CloseHandle(h);
    CHECK(r.begin != RK_OK);
    CHECK(r.error.find("locked.mkv") != std::string::npos);
    CHECK(exists(out));  // the other program's file is left alone
}

TEST_CASE("errors: invalid characters in a token-built file name are replaced, not fatal") {
    auto j = x264();
    for (auto& n : j["nodes"])
        if (n["type"] == "output.file") n["data"]["filename"] = "{host_dir}/a:b*c?{scene}.mkv";
    auto r = encode(j, out_path("ignored.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
}

TEST_CASE("errors: encoder that can't take the frame size") {
    // libx264 refuses odd dimensions for 4:2:0.
    EncodeOpts o;
    o.width = 321;
    o.height = 181;
    auto out = out_path("odd-size.mkv");
    auto r = encode(x264(), out, o);
    if (r.begin == RK_OK && r.finish == RK_OK) {
        MESSAGE("the encoder accepted 321x181 (scaled or padded): nothing to check");
        return;
    }
    CHECK(!r.error.empty());
    CHECK_FALSE(exists(out));
}

TEST_CASE("errors: unknown encoder option is reported but not fatal; bad option value is fatal and readable") {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"no_such_option", "1"}}}}, "matroska");
    auto r = encode(j, out_path("unknown-opt.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);

    auto j2 = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"crf", "not-a-number"}}}}, "matroska");
    auto out2 = out_path("bad-value.mkv");
    auto r2 = encode(j2, out2, {});
    CHECK(r2.begin != RK_OK);
    CHECK(r2.error.find("crf") != std::string::npos);
    CHECK_FALSE(exists(out2));
}

TEST_CASE("errors: broken scene JSON and wrong ABI version are refused with a reason") {
    rk_scene* s = nullptr;
    CHECK(rk_scene_load_json(ctx(), "{ not json", &s) != RK_OK);
    CHECK(std::string(rk_context_last_error(ctx())).size() > 5);
    CHECK(rk_scene_load_json(ctx(), R"({"schemaVersion":1,"nodes":"nope"})", &s) != RK_OK);

    rk_context_desc d{};
    d.struct_size = sizeof d;
    d.abi_version = RK_ABI_VERSION + 1000;
    rk_context* c = nullptr;
    CHECK(rk_context_create(&d, &c) != RK_OK);
    rk_context_destroy(c);
}

TEST_CASE("errors: FFmpeg folder without FFmpeg gives RK_E_FFMPEG_MISSING and a reason") {
    rk_context_desc d{};
    d.struct_size = sizeof d;
    d.abi_version = RK_ABI_VERSION;
    auto empty = out_path("no-ffmpeg-here");
    fs::create_directories(fs::path(std::u8string(empty.begin(), empty.end())));
    d.ffmpeg_dir = empty.c_str();
    const std::string store = out_path("store");  // keep it alive while the core reads it
    d.store_dir = store.c_str();
    rk_context* c = nullptr;
    rk_result r = rk_context_create(&d, &c);
    // The process already has Reflekt's FFmpeg loaded (delay-load binds once), so a second
    // context may still succeed; what must never happen is a crash or an empty reason.
    if (r != RK_OK) {
        CHECK(r == RK_E_FFMPEG_MISSING);
        REQUIRE(c);
        CHECK(std::string(rk_context_last_error(c)).find("no-ffmpeg-here") != std::string::npos);
    }
    rk_context_destroy(c);
}

TEST_CASE("errors: API misuse is refused, not crashed") {
    CHECK(rk_export_begin(ctx(), nullptr, nullptr) != RK_OK);
    rk_export_desc d{sizeof d};
    rk_export* ex = nullptr;
    CHECK(rk_export_begin(ctx(), &d, &ex) != RK_OK);  // no scene
    CHECK(rk_export_push_video(nullptr, nullptr) != RK_OK);
    CHECK(rk_export_finish(nullptr) != RK_OK);
    rk_export_cancel(nullptr);
    rk_export_destroy(nullptr);
    CHECK(rk_transcode_start(ctx(), nullptr, nullptr) != RK_OK);
    rk_transcode_cancel(nullptr);
    rk_transcode_destroy(nullptr);
    CHECK(rk_media_probe_json(ctx(), nullptr) == nullptr);
}

TEST_CASE("errors: pushing after cancel, finishing twice, destroying mid-export") {
    rk_scene* s = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), x264().dump().c_str(), &s) == RK_OK);
    rk_stream_info v{sizeof v};
    v.width = 320; v.height = 180; v.fps_num = 30; v.fps_den = 1; v.pixel_format = RK_PIX_BGRA8; v.total_frames = -1;
    rk_audio_info a{sizeof a};
    a.sample_rate = 48000; a.channels = 2; a.channel_layout = "stereo"; a.planar_float = 1; a.track_index = -1;
    auto out = out_path("misuse.mkv");
    rk_export_desc d{sizeof d};
    d.scene = s; d.host_output_path = out.c_str(); d.video = &v; d.audio = &a; d.audio_count = 1;
    std::vector<uint8_t> px(320 * 180 * 4, 128);
    rk_video_frame f{sizeof f};
    f.planes[0] = px.data(); f.strides[0] = 320 * 4;

    rk_export* ex = nullptr;
    REQUIRE(rk_export_begin(ctx(), &d, &ex) == RK_OK);
    f.pts = 0;
    CHECK(rk_export_push_video(ex, &f) == RK_OK);
    rk_export_cancel(ex);
    f.pts = 1;
    CHECK(rk_export_push_video(ex, &f) == RK_E_CANCELLED);
    CHECK(rk_export_finish(ex) == RK_E_CANCELLED);
    CHECK(rk_export_finish(ex) != RK_OK);  // again: same answer, no crash
    rk_export_destroy(ex);
    CHECK_FALSE(exists(out));

    // Destroy without finish while encoders are busy: joins threads, removes the file.
    REQUIRE(rk_export_begin(ctx(), &d, &ex) == RK_OK);
    for (int i = 0; i < 20; ++i) {
        f.pts = i;
        rk_export_push_video(ex, &f);
    }
    rk_export_destroy(ex);
    CHECK_FALSE(exists(out));
    rk_scene_destroy(s);
}
