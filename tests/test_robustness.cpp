// Second review pass: paths Windows makes awkward, encoder threading, and
// exports repeated in one process (a Premiere session).
#include "helpers.h"

#include <doctest/doctest.h>

#ifdef _WIN32
#include "export.h"
#include <windows.h>
#include <psapi.h>
#endif

#include <chrono>
#include <filesystem>
#include <thread>

using namespace th;
namespace fs = std::filesystem;

namespace {

[[maybe_unused]] fs::path wide(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
#ifdef _WIN32
// Win32 stops at MAX_PATH without this prefix; the test checks files the same way Explorer would.
fs::path extended(const fs::path& p) { return fs::path(L"\\\\?\\" + p.wstring()); }
#endif

[[maybe_unused]] json x264() { return simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac"); }

std::string video_packets(const std::string& file) {
    return run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + file + "\" -map 0:v -c copy -f framemd5 -");
}

}  // namespace

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("paths: an output name outside the ANSI code page is written and read back") {
    // "çıktı 日本語 ö.mkv": Turkish, Japanese, and a space.
    auto out = out_path("\xC3\xA7\xC4\xB1kt\xC4\xB1 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xC3\xB6.mkv");
    auto r = encode(x264(), out);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(fs::exists(wide(out)));
    CHECK(ffprobe(out)["streams"][0]["nb_read_frames"] == "30");
}
#endif  // _WIN32

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("paths: an output path longer than 260 characters is written, and removed again on cancel") {
    // In the temp folder, not the test output folder: that one is emptied with calls that
    // stop at MAX_PATH, so anything left here after a crash would break the next run's clean-up.
    fs::path dir = fs::temp_directory_path() / ("reflekt-long-" + std::to_string(GetCurrentProcessId()));
    dir.make_preferred();  // the prefix needs backslashes
    std::error_code ec;
    std::vector<fs::path> made;
    struct Cleanup {
        std::vector<fs::path>& dirs;
        fs::path file;
        ~Cleanup() {
            DeleteFileW(extended(file).c_str());
            for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) RemoveDirectoryW(extended(*it).c_str());
        }
    } cleanup{made, {}};
    for (int i = 0; i < 7; ++i) {
        if (i > 0) dir /= "long-" + std::to_string(i) + std::string(40, 'x');
        REQUIRE((CreateDirectoryW(extended(dir).c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS));
        made.push_back(dir);
    }
    const fs::path file = dir / "out.mkv";
    cleanup.file = file;
    REQUIRE(file.wstring().size() > 300);
    const auto u = file.u8string();
    const std::string out(u.begin(), u.end());  // as a host hands it over: no \\?\ prefix

    auto r = encode(x264(), out);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);
    CHECK(fs::exists(extended(file)));
    fs::remove(extended(file), ec);

    EncodeOpts o;
    o.frames = 300;
    o.cancel_after = 10;
    r = encode(x264(), out, o);
    CHECK(r.finish == RK_E_CANCELLED);
    CHECK_FALSE(fs::exists(extended(file)));  // the partial file must not stay behind
}
#endif  // _WIN32

TEST_CASE("encoder threads: ProRes, DNxHR and FFV1 write the same packets on every core as on one") {
    struct Case { const char *name, *encoder, *muxer, *file; json data; };
    const Case cases[] = {
        {"ProRes", "prores_ks", "mov", "mov", {{"options", {{"profile", "3"}}}, {"pixelFormat", "yuv422p10le"}}},
        {"DNxHR", "dnxhd", "mov", "mov", {{"options", {{"profile", "dnxhr_hqx"}}}, {"pixelFormat", "yuv422p10le"}}},
        {"FFV1", "ffv1", "matroska", "mkv", {{"options", {{"level", "3"}}}, {"pixelFormat", "yuv422p10le"}}},
    };
    EncodeOpts o;
    o.width = 1280;
    o.height = 720;
    o.frames = 12;
    o.audio_layout = "";
    for (auto& c : cases) {
        CAPTURE(c.name);
        json one = c.data;
        one["global"] = {{"threads", 1}};
        auto a = out_path(std::string("threads-default-") + c.encoder + "." + c.file);
        auto b = out_path(std::string("threads-one-") + c.encoder + "." + c.file);
        REQUIRE(encode(simple_scene(c.encoder, c.data, c.muxer), a, o).finish == RK_OK);
        REQUIRE(encode(simple_scene(c.encoder, one, c.muxer), b, o).finish == RK_OK);
        auto pa = video_packets(a), pb = video_packets(b);
        CHECK(pa.size() > 100);
        CHECK(pa == pb);
    }
}

TEST_CASE("encoder threads: ProRes uses more than one core unless the scene says otherwise") {
    EncodeOpts o;
    o.width = 1920;
    o.height = 1080;
    o.frames = 16;
    o.audio_layout = "";
    json data = {{"options", {{"profile", "3"}}}, {"pixelFormat", "yuv422p10le"}};
    json one = data;
    one["global"] = {{"threads", 1}};
    auto timed = [&](const json& d, const char* file) {
        const auto t0 = std::chrono::steady_clock::now();
        auto result = encode(simple_scene("prores_ks", d, "mov"), out_path(file), o);
        REQUIRE_MESSAGE(result.finish == RK_OK, result.error);
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        MESSAGE("16 frames of 1080p ProRes HQ: " << elapsed << " s on " << result.video_threads << " thread(s)");
        return result.video_threads;
    };
    // Inspect the opened encoder. A wall-clock speedup also measures VM contention and sanitizer overhead.
    const int automatic = timed(data, "threads-speed-default.mov");
    const int explicit_one = timed(one, "threads-speed-one.mov");
    CHECK(explicit_one == 1);
    if (std::thread::hardware_concurrency() >= 4) CHECK(automatic > 1);
}

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("repeated exports in one process don't pile up handles, threads or memory") {
    auto usage = [] {
        struct { DWORD handles = 0; double private_mb = 0; } u;
        GetProcessHandleCount(GetCurrentProcess(), &u.handles);
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof pmc;
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc)) u.private_mb = (double)pmc.PrivateUsage / 1048576.0;
        return u;
    };
    EncodeOpts o;
    o.frames = 12;
    auto scene = x264();
    auto out = out_path("repeat.mkv");
    for (int i = 0; i < 6; ++i) REQUIRE(encode(scene, out, o).finish == RK_OK);  // pools, caches and lazy DLL loads settle
    const auto before = usage();
    const int rounds = 40;  // 400 gave the same numbers: memory steps up ~16 MB once, then stays flat
    for (int i = 0; i < rounds; ++i) REQUIRE(encode(scene, out, o).finish == RK_OK);
    const auto after = usage();
    MESSAGE(rounds << " exports: handles " << before.handles << " -> " << after.handles << ", private memory " << before.private_mb << " -> "
                   << after.private_mb << " MB");
    CHECK((int)after.handles - (int)before.handles < 10);  // a leaked thread, event or file per export would be 40+
    CHECK(after.private_mb - before.private_mb < 24.0);     // well under 1 MB per export
}
#endif  // _WIN32

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("repeated NVENC exports don't pile up handles or memory (skipped when no usable NVIDIA GPU)") {
    if (!usable_encoder("h264_nvenc")) {
        MESSAGE("h264_nvenc not usable here: skipped");
        return;
    }
    auto handles = [] {
        DWORD n = 0;
        GetProcessHandleCount(GetCurrentProcess(), &n);
        return (int)n;
    };
    EncodeOpts o;
    o.width = 640;
    o.height = 360;
    o.frames = 12;
    o.pix = RK_PIX_YUV420P8;
    auto scene = simple_scene("h264_nvenc", json::object(), "mp4", "aac");
    auto out = out_path("repeat-nvenc.mp4");
    for (int i = 0; i < 4; ++i) REQUIRE(encode(scene, out, o).finish == RK_OK);
    const int before = handles();
    for (int i = 0; i < 16; ++i) REQUIRE(encode(scene, out, o).finish == RK_OK);
    const int after = handles();
    MESSAGE("16 NVENC exports: handles " << before << " -> " << after);
    CHECK(after - before < 10);
}
#endif  // _WIN32

#ifdef _WIN32  // Windows behaviour (paths, processes, DLLs)
TEST_CASE("errors: the disk stops taking writes mid-export: a reason, no hang, no partial file") {
    // A full disk can't be staged without administrator rights, so the same thing is forced
    // on a real file: once the export has started, another handle locks the region just
    // ahead of what has been written, and Windows refuses the writes that reach it (as it
    // refuses them when no space is left). The muxer gets the same failed write either way.
    rk_scene* s = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), simple_scene("ffv1", json::object(), "matroska").dump().c_str(), &s) == RK_OK);
    rk_stream_info v{sizeof v};
    v.width = 640; v.height = 360; v.fps_num = 30; v.fps_den = 1; v.pixel_format = RK_PIX_BGRA8; v.total_frames = -1;
    auto out = out_path("write-fails.mkv");
    rk_export_desc d{sizeof d};
    d.scene = s; d.host_output_path = out.c_str(); d.video = &v;
    rk_export* ex = nullptr;
    REQUIRE(rk_export_begin(ctx(), &d, &ex) == RK_OK);

    REQUIRE(ex->targets.size() == 1);
    const auto staged = ex->targets.front()->staging_path;
    REQUIRE(!staged.empty());
    CHECK_FALSE(fs::exists(wide(out)));
    HANDLE other = CreateFileW(staged.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(other != INVALID_HANDLE_VALUE);
    OVERLAPPED at{};
    at.Offset = 512 * 1024;  // the first half megabyte goes through
    REQUIRE(LockFileEx(other, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 0xFFFFFFFF, 0, &at));

    std::vector<uint8_t> px(640 * 360 * 4);
    rk_video_frame f{sizeof f};
    f.planes[0] = px.data(); f.strides[0] = 640 * 4;
    unsigned seed = 1;
    rk_result pushed = RK_OK;
    int frames = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (; frames < 600 && pushed == RK_OK; ++frames) {
        for (auto& b : px) b = (uint8_t)((seed = seed * 1664525u + 1013904223u) >> 24);  // noise: lossless FFV1 can't shrink it
        f.pts = frames;
        pushed = rk_export_push_video(ex, &f);
    }
    const rk_result finished = rk_export_finish(ex);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const std::string error = rk_export_last_error(ex);
    rk_export_destroy(ex);
    CloseHandle(other);
    rk_scene_destroy(s);

    MESSAGE("writes refused after " << frames << " frames, " << secs << " s: " << error);
    CHECK(frames < 600);          // the export noticed and stopped taking frames
    CHECK(finished != RK_OK);
    CHECK(secs < 20);             // and didn't hang
    CHECK_MESSAGE(error.find("write-fails.mkv") != std::string::npos, error);
    CHECK_FALSE(fs::exists(staged));
    CHECK_FALSE(fs::exists(staged.parent_path()));
    CHECK_FALSE(fs::exists(wide(out)));
}
#endif  // _WIN32
