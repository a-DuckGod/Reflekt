// M5 error-handling pass: every failure must give a readable reason, never crash,
// and never leave a partial file behind.
#include "helpers.h"

#include <doctest/doctest.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <filesystem>
#include <fstream>

using namespace th;
namespace fs = std::filesystem;

namespace {
bool exists(const std::string& p) { return fs::exists(fs::path(std::u8string(p.begin(), p.end()))); }
json x264() { return simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac"); }
}  // namespace

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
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
#endif  // _WIN32

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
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
#endif  // _WIN32

TEST_CASE("errors: invalid characters in a token-built file name are replaced, not fatal") {
    auto j = x264();
    for (auto& n : j["nodes"])
        if (n["type"] == "output.file") n["data"]["filename"] = "{host_dir}/a:b*c?{scene}.mkv";
    auto r = encode(j, out_path("ignored.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
}

TEST_CASE("errors: a scene name with a slash stays one file name") {
    auto j = x264();
    j["name"] = "Clips/Final: v2";
    for (auto& n : j["nodes"])
        if (n["type"] == "output.file") n["data"]["filename"] = "{host_dir}/{scene}.mkv";
    auto r = encode(j, out_path("ignored.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(exists(out_path("Clips_Final_ v2.mkv")));
}

TEST_CASE("errors: a scene setting of the wrong type fails the export with a reason, not the process") {
    // The audio chain used to throw while it was built, after the video chain's encoder worker
    // started, and destroying that running thread called std::terminate. Validation now names
    // the setting first; export_begin still catches anything that throws part-way.
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac", {{"global", {{"bitrate", 320000}}}});
    auto out = out_path("wrong-type.mkv");
    auto r = encode(j, out, {});
    CHECK(r.begin == RK_E_SCENE_INVALID);
    CHECK(r.error.find("wrong type") != std::string::npos);
    CHECK_FALSE(exists(out));

    // Same after the outputs are open: a malformed attachment entry.
    auto j2 = x264();
    for (auto& n : j2["nodes"])
        if (n["type"] == "muxer") n["data"]["attachments"] = json::array({5});
    auto out2 = out_path("wrong-type-attachment.mkv");
    auto r2 = encode(j2, out2, {});
    CHECK(r2.begin == RK_E_SCENE_INVALID);
    CHECK(r2.error.find("wrong type") != std::string::npos);
    CHECK_FALSE(exists(out2));
}

TEST_CASE("errors: settings of the wrong type are findings on their node, before any export") {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}, {"crf", 18}}}}, "matroska", "aac",
                          {{"global", {{"bitrate", 320000}}}});
    for (auto& n : j["nodes"]) {
        if (n["type"] == "input.audio") n["data"]["tracks"] = json::array({"1"});
        if (n["type"] == "muxer") n["data"]["attachments"] = json::array({5});
    }
    node(j, "pp", "postprocess", {{"command", "notify.exe"}, {"waitForExit", "yes"}});
    auto f = findings(j);
    auto has = [&](const std::string& code, const std::string& sev, const std::string& node, const std::string& setting) {
        for (auto& x : f)
            if (x.value("code", "") == code && x.value("severity", "") == sev && x.value("nodeId", "") == node &&
                x.value("message", "").find("'" + setting + "'") != std::string::npos)
                return true;
        return false;
    };
    CHECK(has("E_FIELD_TYPE", "error", "aenc", "global.bitrate"));  // the export reads it strictly
    CHECK(has("W_FIELD_TYPE", "warning", "venc", "options.crf"));   // silently skipped before: now said
    CHECK(has("E_FIELD_TYPE", "error", "ain", "tracks"));
    CHECK(has("E_FIELD_TYPE", "error", "mux", "attachments[0]"));
    CHECK(has("E_FIELD_TYPE", "error", "pp", "waitForExit"));

    // The host hints still describe the scene (they used to come back as {}).
    rk_scene* s = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_OK);
    auto hints = json::parse(rk_scene_host_hints_json(s));
    CHECK(hints["video"]["used"] == true);
    CHECK(hints["audio"]["used"] == true);
    rk_scene_destroy(s);
}

TEST_CASE("errors: optional scene fields of the wrong type are a broken scene, with a reason") {
    auto j = x264();
    j["description"] = 5;
    rk_scene* s = nullptr;
    CHECK(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_E_SCENE_INVALID);
    CHECK(std::string(rk_context_last_error(ctx())).find("invalid scene") != std::string::npos);
    auto j2 = x264();
    j2["nodes"][0]["enabled"] = "yes";
    CHECK(rk_scene_load_json(ctx(), j2.dump().c_str(), &s) == RK_E_SCENE_INVALID);
}

TEST_CASE("errors: finishing a handle whose begin failed doesn't report success") {
    auto j = simple_scene("no_such_encoder", json::object(), "matroska");
    rk_scene* s = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_OK);
    rk_stream_info v{sizeof v};
    v.width = 320; v.height = 180; v.fps_num = 30; v.fps_den = 1; v.pixel_format = RK_PIX_BGRA8; v.total_frames = -1;
    auto out = out_path("never.mkv");
    rk_export_desc d{sizeof d};
    d.scene = s; d.host_output_path = out.c_str(); d.video = &v;
    rk_export* ex = nullptr;
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_SCENE_INVALID);
    REQUIRE(ex);
    CHECK(rk_export_finish(ex) != RK_OK);
    rk_export_destroy(ex);
    rk_scene_destroy(s);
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
    // FFmpeg only says "Generic error in an external library": the reason has to come from us.
    CHECK_MESSAGE(r.error.find("321x181") != std::string::npos, r.error);
    CHECK_MESSAGE(r.error.find("even") != std::string::npos, r.error);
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

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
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
#endif  // _WIN32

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

TEST_CASE("errors: short packed and chroma strides are rejected before reading the host buffer") {
    for (auto format : {RK_PIX_BGRA8, RK_PIX_BGRA32F, RK_PIX_YUV420P8, RK_PIX_P010}) {
        CAPTURE(format);
        EncodeOpts o;
        o.pix = format;
        o.frames = 1;
        o.frame = [format](const rk_stream_info&, int64_t, rk_video_frame& f) {
            const int plane = format == RK_PIX_YUV420P8 || format == RK_PIX_P010 ? 1 : 0;
            f.strides[plane] = -1;
        };
        auto r = encode(x264(), out_path("short-stride.mkv"), o);
        REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
        CHECK(r.push == RK_E_INVALID_ARG);
        CHECK(r.error.find("stride") != std::string::npos);
    }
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
    d.struct_size = offsetof(rk_export_desc, audio);
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_INVALID_ARG);
    d.struct_size = sizeof d;
    v.struct_size = offsetof(rk_stream_info, fps_num);
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_INVALID_ARG);
    v.struct_size = sizeof v;
    a.struct_size = offsetof(rk_audio_info, channels);
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_INVALID_ARG);
    a.struct_size = sizeof a;
    d.audio = nullptr;
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_INVALID_ARG);
    CHECK(std::string(rk_context_last_error(ctx())).find("audio") != std::string::npos);
    d.audio = &a;
    d.chapter_count = 1;
    CHECK(rk_export_begin(ctx(), &d, &ex) == RK_E_INVALID_ARG);
    CHECK(std::string(rk_context_last_error(ctx())).find("chapter") != std::string::npos);
    d.chapter_count = 0;

    REQUIRE(rk_export_begin(ctx(), &d, &ex) == RK_OK);
    rk_progress prefix{offsetof(rk_progress, encode_fps)};
    prefix.frames_encoded = -1;
    prefix.encode_fps = -1;
    prefix.bytes_written = -1;
    rk_export_get_progress(ex, &prefix);
    CHECK(prefix.frames_encoded == 0);
    CHECK(prefix.encode_fps == -1);
    CHECK(prefix.bytes_written == -1);
    f.struct_size = offsetof(rk_video_frame, planes);
    CHECK(rk_export_push_video(ex, &f) == RK_E_INVALID_ARG);
    f.struct_size = sizeof f;
    const float sample = 0;
    const float* missing_channel[] = {&sample, nullptr};
    CHECK(rk_export_push_audio(ex, 0, missing_channel, 1) == RK_E_INVALID_ARG);
    CHECK(std::string(rk_export_last_error(ex)).find("plane 1") != std::string::npos);
    rk_export_destroy(ex);

    REQUIRE(rk_export_begin(ctx(), &d, &ex) == RK_OK);
    rk_video_frame no_plane{sizeof no_plane};  // a host bug: refused, not read from address 0
    no_plane.strides[0] = 320 * 4;
    CHECK(rk_export_push_video(ex, &no_plane) == RK_E_INVALID_ARG);
    rk_export_destroy(ex);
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

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("approval: a scene's network outputs, outside file names and attachments run only once approved here") {
    // File names that stay in the folder the host exports to need nothing.
    for (const char* ok : {"{host_path}", "", "{host_path}.srt", "{host_dir}/{scene}.mkv", "{host_dir}\\sub\\{host_name}.mp4"})
        CHECK_MESSAGE(rk_store_is_destination_trusted(ctx(), "file", ok) == 1, ok);
    for (const char* bad : {"D:/x.mkv", "\\\\server\\share\\x.mkv", "{host_dir}x.mkv", "{host_dir}/../x.mkv", "{host_dir}/.. /x.mkv",
                            "{host_path}/.../x"})
        CHECK_MESSAGE(rk_store_is_destination_trusted(ctx(), "file", bad) == 0, bad);
    CHECK(rk_store_set_destination_trusted(ctx(), "printer", "x", 1) == RK_E_INVALID_ARG);

    auto attach = out_path("gate-attachment.txt");
    { std::ofstream(fs::path(std::u8string(attach.begin(), attach.end()))) << "not for sharing"; }
    auto outside = out_path("gate-outside.mkv");  // absolute: not in the folder the host exports to
    fs::remove(fs::path(std::u8string(outside.begin(), outside.end())));
    auto j = x264();
    for (auto& n : j["nodes"]) {
        if (n["type"] == "output.file") n["data"]["filename"] = outside;
        if (n["type"] == "muxer") n["data"]["attachments"] = json::array({{{"path", attach}}});
    }
    rk_store_set_destination_trusted(ctx(), "file", outside.c_str(), 0);
    rk_store_set_destination_trusted(ctx(), "attachment", attach.c_str(), 0);
    auto f = findings(j);
    CHECK(has_finding(f, "E_OUTPUT_UNAPPROVED", "error"));
    CHECK(has_finding(f, "W_ATTACHMENT_UNAPPROVED", "warning"));
    auto r = encode(j, out_path("gate-host.mkv"), {});
    CHECK(r.begin == RK_E_SCENE_INVALID);
    CHECK(r.error.find("hasn't been approved") != std::string::npos);
    CHECK_FALSE(exists(outside));

    // Scene Test discards file output, so it runs without that approval.
    EncodeOpts scene_test;
    scene_test.flags = RK_EXPORT_NULL_OUTPUT;
    CHECK(encode(j, out_path("gate-host.mkv"), scene_test).finish == RK_OK);

    // File approved, attachment not: the export runs and leaves the attachment out.
    REQUIRE(rk_store_set_destination_trusted(ctx(), "file", outside.c_str(), 1) == RK_OK);
    r = encode(j, out_path("gate-host.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    auto attachments = [&] {  // not ffprobe(): its frame count fails on attachment streams
        int n = 0;
        auto p = json::parse(run("\"" REFLEKT_FFPROBE "\" -v error -show_entries stream=codec_type -of json \"" + outside + "\""), nullptr, false);
        if (p.is_object() && p.contains("streams"))
            for (auto& s : p["streams"]) n += s.value("codec_type", "") == "attachment";
        return n;
    };
    CHECK(attachments() == 0);
    REQUIRE(rk_store_set_destination_trusted(ctx(), "attachment", attach.c_str(), 1) == RK_OK);
    r = encode(j, out_path("gate-host.mkv"), {});
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(attachments() == 1);
    CHECK_FALSE(has_finding(findings(j), "E_OUTPUT_UNAPPROVED"));
    CHECK_FALSE(has_finding(findings(j), "W_ATTACHMENT_UNAPPROVED"));

    // Revoked: refused again.
    REQUIRE(rk_store_set_destination_trusted(ctx(), "file", outside.c_str(), 0) == RK_OK);
    CHECK(rk_store_is_destination_trusted(ctx(), "file", outside.c_str()) == 0);
    rk_store_set_destination_trusted(ctx(), "attachment", attach.c_str(), 0);

    // A network output is refused until approved, Scene Test included (it still sends).
    auto net = x264();
    node(net, "mux2", "muxer", {{"format", "mpegts"}});
    node(net, "net", "output.network", {{"url", "tcp://127.0.0.1:9"}});
    link(net, "venc", "mux2", "in0");
    link(net, "mux2", "net");
    rk_store_set_destination_trusted(ctx(), "network", "tcp://127.0.0.1:9", 0);
    CHECK(has_finding(findings(net), "E_OUTPUT_UNAPPROVED", "error"));
    CHECK(encode(net, out_path("gate-net.mkv"), scene_test).begin == RK_E_SCENE_INVALID);
}
#endif  // _WIN32
