#include "helpers.h"
#include "log.h"
#include "scene.h"
#include "store.h"
#include "tokens.h"

#include <doctest/doctest.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#endif

#include <atomic>
#include <ctime>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include <libavutil/log.h>
}

using namespace th;

TEST_CASE("filename tokens expand; unknown tokens stay visible") {
    rk::TokenContext c;
    c.host_path = "D:/Exports/My Sequence.mp4";
    c.scene = "YouTube";
    c.ext = "mkv";
    c.width = 1920;
    c.height = 1080;
    c.fps = 59.94;
    std::tm tm{};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 9;
    tm.tm_mday = 17;
    tm.tm_hour = 13;
    tm.tm_min = 5;
    tm.tm_sec = 9;
#ifdef _WIN32
    c.now = std::chrono::system_clock::from_time_t(_mkgmtime(&tm));
#else
    c.now = std::chrono::system_clock::from_time_t(timegm(&tm));
#endif
    CHECK(rk::expand_tokens("{host_path}", c) == "D:/Exports/My Sequence.mp4");
    CHECK(rk::expand_tokens("{host_dir}/{host_name}-{scene}.{ext}", c) == "D:/Exports/My Sequence-YouTube.mkv");
    CHECK(rk::expand_tokens("{width}x{height}@{fps}", c) == "1920x1080@59.94");
    for (auto [fps, text] : {std::pair{29.97002997, "29.97"}, {23.976, "23.976"}, {30.0, "30"}, {120.0, "120"}, {0.0, ""}}) {
        c.fps = fps;
        CHECK(rk::expand_tokens("{fps}", c) == text);
    }
    CHECK(rk::expand_tokens("{nope}", c) == "{nope}");
    CHECK(rk::expand_tokens("{iso_datetime}", c).size() == 15);  // local time, e.g. 20261017T160509
    CHECK(rk::sanitize_filename("D:/x/a:b?c.mp4") == "D:/x/a_b_c.mp4");
    CHECK(rk::sanitize_component("Clips/Final\\v2: \"best\"") == "Clips_Final_v2_ _best_");
    CHECK(rk::sanitize_component("..") == "__");
    CHECK(rk::sanitize_component(". .") == "_ _");
    CHECK(rk::sanitize_component("v1.0...") == "v1.0...");
}

TEST_CASE("post-process commands: quotes Reflekt adds never touch another quote") {
    // Found by tests/fuzz/fuzz_command_tokens. Windows reads "" inside quotes as a literal
    // quote, and a backslash before a quote as an escape, so these used to change arguments.
    rk::TokenContext c;
    c.extra["folder"] = "D:\\";  // a folder that ends in a backslash
    c.extra["output_path"] = "D:/My Exports/a.mkv";
    c.extra["empty"] = "";
    auto cmd = [&](const std::string& t) { return rk::expand_command_tokens(t, c); };
    // An empty value next to the template's own quotes carries on inside them.
    CHECK(cmd("tool.exe {empty}\"x y\"") == "tool.exe \"x y\"");
    CHECK(cmd("tool.exe \"\"{empty}") == "tool.exe \"\"");
    CHECK(cmd("tool.exe \"x y\"{empty}") == "tool.exe \"x y\"");
    CHECK(cmd("tool.exe {empty}{empty}") == "tool.exe \"\"");
    CHECK(cmd("tool.exe {output_path}{output_path}") == "tool.exe \"D:/My Exports/a.mkvD:/My Exports/a.mkv\"");
    // Backslashes meant literally are doubled when a quote Reflekt adds follows them.
    CHECK(cmd("tool.exe {folder}{output_path}") == "tool.exe D:\\\\\"D:/My Exports/a.mkv\"");
    CHECK(cmd("tool.exe \\{output_path}") == "tool.exe \\\\\"D:/My Exports/a.mkv\"");
    CHECK(cmd("tool.exe \"{folder}\"{output_path}") == "tool.exe \"D:\\D:/My Exports/a.mkv\"");
    // ...and a backslash the template escapes a quote with keeps doing so.
    CHECK(cmd("tool.exe {folder}\\\"x") == "tool.exe D:\\\\\\\"x");
}

#ifdef _WIN32  // Windows command-line rules
namespace {
// How Windows (and so the started program) splits a command line into arguments.
std::vector<std::wstring> argv_of(const std::string& cmdline) {
    std::wstring w(cmdline.begin(), cmdline.end());  // ASCII in these tests
    int n = 0;
    wchar_t** a = CommandLineToArgvW(w.c_str(), &n);
    std::vector<std::wstring> out(a, a + n);
    LocalFree(a);
    return out;
}
using Args = std::vector<std::wstring>;
}  // namespace

TEST_CASE("post-process commands: each filled-in value stays one argument and can't add any") {
    rk::TokenContext c;
    c.host_path = "D:\\a.mp4";
    c.scene = "x\" --delete-everything \"y";
    c.extra["output_path"] = "D:/My Exports/a.mkv";
    c.extra["frames"] = "30";
    c.extra["empty"] = "";
    c.extra["shell"] = "a&b|c";
    c.extra["folder"] = "D:\\";
    auto cmd = [&](const std::string& t) { return rk::expand_command_tokens(t, c); };
    // Unquoted in the template, with spaces: quoted, one argument.
    CHECK(cmd("tool.exe {output_path}") == "tool.exe \"D:/My Exports/a.mkv\"");
    CHECK(argv_of(cmd("tool.exe {output_path}")) == Args{L"tool.exe", L"D:/My Exports/a.mkv"});
    // Already quoted by the template: left as is, not quoted twice.
    CHECK(cmd("tool.exe \"{output_path}\"") == "tool.exe \"D:/My Exports/a.mkv\"");
    CHECK(cmd("tool.exe --out={output_path}") == "tool.exe --out=\"D:/My Exports/a.mkv\"");
    CHECK(argv_of(cmd("tool.exe --out={output_path}")) == Args{L"tool.exe", L"--out=D:/My Exports/a.mkv"});
    // A scene name with quotes can't close the template's quotes and add arguments.
    CHECK(argv_of(cmd("tool.exe \"{scene}\" --safe")) == Args{L"tool.exe", L"x' --delete-everything 'y", L"--safe"});
    CHECK(argv_of(cmd("tool.exe {scene} --safe")) == Args{L"tool.exe", L"x' --delete-everything 'y", L"--safe"});
    // A folder ending in a backslash right before the closing quote: still one argument.
    CHECK(cmd("tool.exe \"{host_dir}\" --safe") == "tool.exe \"D:\\\\\" --safe");
    CHECK(argv_of(cmd("tool.exe \"{host_dir}\" --safe")) == Args{L"tool.exe", L"D:\\", L"--safe"});
    CHECK(cmd("copy a.mkv {host_dir}") == "copy a.mkv D:\\");  // nothing to quote
    // Shell characters and empty values outside quotes are quoted; plain values untouched.
    CHECK(cmd("cmd /c echo {shell}") == "cmd /c echo \"a&b|c\"");
    CHECK(argv_of(cmd("tool.exe {empty} {frames}")) == Args{L"tool.exe", L"", L"30"});
    CHECK(cmd("{nope} {frames}") == "{nope} 30");
    // Quotes Reflekt adds next to other quotes (see the test above).
    CHECK(argv_of(cmd("tool.exe {empty}\"x y\"")) == Args{L"tool.exe", L"x y"});
    CHECK(argv_of(cmd("tool.exe \"\"{empty}")) == Args{L"tool.exe", L""});
    CHECK(argv_of(cmd("tool.exe {empty}{empty}")) == Args{L"tool.exe", L""});
    CHECK(argv_of(cmd("tool.exe {folder}{output_path}")) == Args{L"tool.exe", L"D:\\D:/My Exports/a.mkv"});
    CHECK(argv_of(cmd("tool.exe \"{folder}\"{output_path}")) == Args{L"tool.exe", L"D:\\D:/My Exports/a.mkv"});
    CHECK(argv_of(cmd("tool.exe {folder}\\\"x")) == Args{L"tool.exe", L"D:\\\"x"});
}
#endif  // _WIN32

TEST_CASE("log: FFmpeg's messages still reach an open context after another context closes") {
    ctx();  // FFmpeg loaded
    struct Sink {
        std::mutex mu;
        std::vector<std::string> lines;
    } sink;
    auto fn = [](void* u, rk_log_level, rk_phase, const char* msg) {
        auto* s = static_cast<Sink*>(u);
        std::lock_guard lk(s->mu);
        s->lines.emplace_back(msg);
    };
    auto got = [&](const std::string& text) {
        std::lock_guard lk(sink.mu);
        for (auto& l : sink.lines)
            if (l.find(text) != std::string::npos) return true;
        return false;
    };
    {
        rk::Logger a;
        a.configure(RK_LOG_DEBUG, fn, &sink);
        a.install_ffmpeg_hook();
        {
            rk::Logger b;  // a second context (e.g. Studio's Scene Test) opens and closes
            b.configure(RK_LOG_DEBUG, nullptr, nullptr);
            b.install_ffmpeg_hook();
        }
        av_log(nullptr, AV_LOG_ERROR, "reflekt log hook test\n");
        CHECK(got("reflekt log hook test"));  // it used to go to stderr: the hook was cleared
    }
}

TEST_CASE("store: atomic save, revision bump, history, optimistic concurrency") {
    auto store = out_dir() / "store-test";
    auto j = scene("Store test");
    j["id"] = "11111111-2222-4333-8444-555555555555";
    node(j, "vin", "input.video", json::object());
    long long rev = 0;
    std::string err;
    REQUIRE(rk::save_scene(store, j.dump(), 0, rev, err));
    CHECK(rev == 1);
    REQUIRE(rk::save_scene(store, j.dump(), 1, rev, err));
    CHECK(rev == 2);
    CHECK(std::filesystem::exists(store / "history" / "11111111-2222-4333-8444-555555555555" / "1.json"));

    // Someone else saved revision 2 meanwhile; a writer that still expects 1 must fail.
    CHECK_FALSE(rk::save_scene(store, j.dump(), 1, rev, err));
    CHECK(err.find("changed on disk") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(store / "history" / "11111111-2222-4333-8444-555555555555" / "2.json"));

    j["revision"] = INT64_MAX;
    CHECK_FALSE(rk::save_scene(store, j.dump(), 2, rev, err));
    CHECK(err.find("revision") != std::string::npos);
    j["revision"] = 2;

    auto list = json::parse(rk::list_scenes_json(store));
    REQUIRE(list.size() == 1);
    CHECK(list[0]["revision"] == 2);
    CHECK(list[0]["name"] == "Store test");

    // Files from a newer Reflekt are never overwritten.
    j["schemaVersion"] = 5;
    CHECK_FALSE(rk::save_scene(store, j.dump(), 0, rev, err));
    const auto path = rk::scene_path(store, j["id"].get<std::string>());
    const auto newer = j.dump();
    REQUIRE(rk::write_file_atomic(path, newer, err));
    j["schemaVersion"] = 1;
    CHECK_FALSE(rk::save_scene(store, j.dump(), 0, rev, err));
    CHECK(err.find("newer") != std::string::npos);
    CHECK(rk::read_text_file(path) == newer);
}

TEST_CASE("store rejects ids that are not UUIDs (they become file names)") {
    auto j = scene();
    j["id"] = "../../evil";
    long long rev;
    std::string err;
    CHECK_FALSE(rk::save_scene(out_dir() / "store-test2", j.dump(), 0, rev, err));
}

TEST_CASE("store: loading by id refuses anything but a scene id (no reading outside the store)") {
    // A valid scene file in the store folder itself, one level above scenes\.
    auto store = std::filesystem::path(std::u8string((const char8_t*)rk_store_dir(ctx())));
    auto j = scene("Outside");
    j["id"] = "44444444-2222-4333-8444-555555555555";
    node(j, "vin", "input.video", json::object());
    { std::ofstream(store / "escape-test.json") << j.dump(); }
    rk_scene* s = nullptr;
    CHECK(rk_scene_load_from_store(ctx(), "..\\escape-test", &s) == RK_E_INVALID_ARG);
    CHECK(s == nullptr);
    CHECK(std::string(rk_context_last_error(ctx())).find("not a scene id") != std::string::npos);
    if (s) rk_scene_destroy(s);
    std::filesystem::remove(store / "escape-test.json");
}

TEST_CASE("store: saves from several threads at once all land, each on its own revision") {
    auto store = out_dir() / "store-concurrent";
    std::filesystem::remove_all(store);
    auto j = scene("Concurrent");
    j["id"] = "33333333-2222-4333-8444-555555555555";
    node(j, "vin", "input.video", json::object());
    const std::string text = j.dump();
    std::atomic<int> failures{0};
    std::string first_error;
    std::mutex mu;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 10; ++i) {
                long long rev = 0;
                std::string err;
                if (!rk::save_scene(store, text, 0, rev, err)) {
                    std::lock_guard lk(mu);
                    if (!failures++) first_error = err;
                }
            }
        });
    for (auto& t : threads) t.join();
    CHECK_MESSAGE(failures == 0, first_error);
    auto saved = json::parse(*rk::read_text_file(rk::scene_path(store, j["id"])));
    CHECK(saved["revision"] == 40);  // no two saves started from the same revision
}

TEST_CASE("library sync: adds new built-ins once, never overwrites, never re-adds after delete") {
    auto store = out_dir() / "store-sync";
    auto lib = out_dir() / "lib-sync";
    std::filesystem::create_directories(lib);
    auto a = scene("Built-in A");
    a["id"] = "aaaaaaaa-0000-4000-8000-000000000001";
    { std::ofstream(lib / "a.json") << a.dump(); }
    std::string err;
    CHECK(rk::sync_library(store, lib, err) == 1);
    CHECK(rk::sync_library(store, lib, err) == 0);  // already offered

    // The user edits A; a later sync must not overwrite it.
    auto edited = a;
    edited["name"] = "My edited A";
    long long rev = 0;
    REQUIRE(rk::save_scene(store, edited.dump(), 0, rev, err));
    CHECK(rk::sync_library(store, lib, err) == 0);
    CHECK(json::parse(*rk::read_text_file(rk::scene_path(store, a["id"])))["name"] == "My edited A");

    // An update ships built-in B: it appears; A is still not touched.
    auto b = scene("Built-in B");
    b["id"] = "bbbbbbbb-0000-4000-8000-000000000002";
    { std::ofstream(lib / "b.json") << b.dump(); }
    CHECK(rk::sync_library(store, lib, err) == 1);

    // The user deletes B: it stays deleted.
    std::filesystem::remove(rk::scene_path(store, b["id"]));
    CHECK(rk::sync_library(store, lib, err) == 0);
    CHECK_FALSE(std::filesystem::exists(rk::scene_path(store, b["id"])));
}
