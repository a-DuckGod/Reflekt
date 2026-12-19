// reflekt-cli — test harness for reflekt_core. Uses only the public C ABI.
//
//   reflekt-cli info
//   reflekt-cli caps [--out file.json]
//   reflekt-cli hw
//   reflekt-cli validate <scene.json>
//   reflekt-cli encode <scene.json> -o <output> [options]   (see --help)
//   reflekt-cli probe <media file>
//   reflekt-cli transcode <scene.json> -i <media file> -o <output>   (the Reflekt Transcode engine)
//   reflekt-cli store-save <scene.json>
//   reflekt-cli store-list
//   reflekt-cli self-test [--quick] [--out DIR] [--keep] [--progress-json]   (for testers; see docs/self-test.md)
#include "selftest.h"
#include "synth.h"

#include <reflekt/product_config.h>
#include <reflekt/reflekt.h>

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <charconv>
#include <chrono>
#include <string_view>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* kUsage = R"(usage:
  reflekt-cli info
  reflekt-cli caps [--out file.json] [--reprobe]
  reflekt-cli hw
  reflekt-cli validate <scene.json>
  reflekt-cli encode <scene.json> -o <output> [options]
      --frames N            video frames to encode (default 120)
      --size WxH            default 1920x1080
      --fps N/D             default 60000/1001
      --pix FMT             bgra8 | bgra16 | bgra32f | vuya8 | yuv420p | yuv420p10 | p010 (default bgra8)
      --field tff|bff       interlaced input
      --range tv|pc  --matrix N  --primaries N  --trc N   host colour tags (FFmpeg names)
      --audio LAYOUT        none | mono | stereo | 5.1 | 5.1(side) (default stereo)
      --audio-tracks K      number of host audio tracks (track_index 0..K-1; default: one master mix)
      --rate HZ             default 48000
      --chapters N          N evenly spaced chapters
      --null                encode but discard output (Scene Test)
      --cancel-after N      cancel after N frames (tests partial-file cleanup)
      --static-source       repeat frame 0 (measures engine throughput without pattern generation)
      --ffmpeg-dir DIR      load FFmpeg from DIR
      --log-file            also write a log file into the store's logs folder
      -v                    debug logging
  reflekt-cli probe <media file>
  reflekt-cli transcode <scene.json> -i <media file> -o <output>   (the Reflekt Transcode engine)
  reflekt-cli store-save <scene.json>
  reflekt-cli store-list
  reflekt-cli approve network|file|attachment <value>   approve a scene's output destination on this PC
  reflekt-cli self-test [options]   export test clips with every encoder and preset, check the files,
                                    and save the results, system info and logs in one zip for testers to send
      --quick               fewer checks, smaller frames (a minute or two)
      --out DIR             where the zip goes (default: the Desktop)
      --keep                keep the test files (in the temp folder, the zip says where)
      --progress-json       one JSON object per line on stdout (Reflekt Studio's Self-test button)
)";

bool g_verbose = false;
const char* kPhaseColor[] = {"\x1b[90m", "\x1b[35m", "\x1b[36m", "\x1b[34m", "\x1b[32m", "\x1b[90m", "\x1b[90m"};
const char* kPhaseName[] = {"PRE-INIT", "INIT", "PRE-OPEN", "OPEN", "ENCODE", "PRE-CLOSE", "CLOSE"};

void RK_CALL on_log(void*, rk_log_level level, rk_phase phase, const char* msg) {
    const char* lc = level == RK_LOG_ERROR ? "\x1b[31m" : level == RK_LOG_WARN ? "\x1b[33m" : "";
    fprintf(stderr, "%s%-9s\x1b[0m %s%s\x1b[0m\n", kPhaseColor[phase], kPhaseName[phase], lc, msg);
}

std::string read_file(const std::string& path) {
    std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    if (!f) {
        fprintf(stderr, "cannot read %s\n", path.c_str());
        exit(2);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

struct Args {
    std::string cmd, scene, out, ffmpeg_dir, out_json, input;
    int frames = 120, w = 1920, h = 1080, fps_n = 60000, fps_d = 1001, rate = 48000, chapters = 0, tracks = 0;
    long long cancel_after = -1;
    rk_pixel_format pix = RK_PIX_BGRA8;
    rk_field_order field = RK_FIELD_PROGRESSIVE;
    std::string audio = "stereo", range, matrix, primaries, trc;
    bool null_out = false, log_file = false, reprobe = false, static_source = false;
};

int color_value(const std::string& kind, const std::string& name) {
    // FFmpeg enum values for the handful of names the CLI accepts.
    static const std::map<std::string, int> range = {{"tv", 1}, {"pc", 2}};
    static const std::map<std::string, int> matrix = {{"bt709", 1}, {"bt601", 6}, {"smpte170m", 6}, {"bt2020nc", 9}};
    static const std::map<std::string, int> prim = {{"bt709", 1}, {"bt2020", 9}, {"smpte170m", 6}};
    static const std::map<std::string, int> trc = {{"bt709", 1}, {"smpte2084", 16}, {"arib-std-b67", 18}, {"iec61966-2-1", 13}};
    const auto& m = kind == "range" ? range : kind == "matrix" ? matrix : kind == "primaries" ? prim : trc;
    auto it = m.find(name);
    if (name.empty()) return 0;
    if (it == m.end()) {
        fprintf(stderr, "unknown %s '%s'\n", kind.c_str(), name.c_str());
        exit(2);
    }
    return it->second;
}

Args parse(int argc, char** argv) {
    Args a;
    if (argc < 2) {
        fputs(kUsage, stderr);
        exit(2);
    }
    a.cmd = argv[1];
    auto number = [](const std::string& flag, std::string_view text, auto minimum) {
        decltype(minimum) value{};
        const auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value < minimum) {
            fprintf(stderr, "invalid value '%.*s' for %s\n", (int)text.size(), text.data(), flag.c_str());
            exit(2);
        }
        return value;
    };
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { fprintf(stderr, "%s needs a value\n", s.c_str()); exit(2); }
            return argv[++i];
        };
        if (s == "-o") a.out = next();
        else if (s == "-i") a.input = next();
        else if (s == "--out") a.out_json = next();
        else if (s == "--frames") a.frames = number(s, next(), 0);
        else if (s == "--size") {
            const auto v = next();
            const auto x = v.find('x');
            if (x == std::string::npos) { fprintf(stderr, "invalid --size '%s' (expected WxH)\n", v.c_str()); exit(2); }
            a.w = number(s, v.substr(0, x), 1);
            a.h = number(s, v.substr(x + 1), 1);
        } else if (s == "--fps") {
            const auto v = next();
            const auto slash = v.find('/');
            a.fps_n = number(s, v.substr(0, slash), 1);
            a.fps_d = slash == std::string::npos ? 1 : number(s, v.substr(slash + 1), 1);
        }
        else if (s == "--pix") {
            static const std::map<std::string, rk_pixel_format> m = {{"bgra8", RK_PIX_BGRA8}, {"bgra16", RK_PIX_BGRA16}, {"bgra32f", RK_PIX_BGRA32F},
                {"vuya8", RK_PIX_VUYA8}, {"vuya32f", RK_PIX_VUYA32F}, {"yuv420p", RK_PIX_YUV420P8}, {"yuv420p10", RK_PIX_YUV420P10}, {"p010", RK_PIX_P010}};
            auto v = next();
            if (!m.count(v)) { fprintf(stderr, "unknown --pix %s\n", v.c_str()); exit(2); }
            a.pix = m.at(v);
        }
        else if (s == "--field") {
            auto v = next();
            if (v == "tff") a.field = RK_FIELD_TFF;
            else if (v == "bff") a.field = RK_FIELD_BFF;
            else { fprintf(stderr, "unknown --field '%s' (expected tff or bff)\n", v.c_str()); exit(2); }
        }
        else if (s == "--range") a.range = next();
        else if (s == "--matrix") a.matrix = next();
        else if (s == "--primaries") a.primaries = next();
        else if (s == "--trc") a.trc = next();
        else if (s == "--audio") a.audio = next();
        else if (s == "--audio-tracks") a.tracks = number(s, next(), 0);
        else if (s == "--rate") a.rate = number(s, next(), 1);
        else if (s == "--chapters") a.chapters = number(s, next(), 0);
        else if (s == "--null") a.null_out = true;
        else if (s == "--cancel-after") a.cancel_after = number(s, next(), 0LL);
        else if (s == "--ffmpeg-dir") a.ffmpeg_dir = next();
        else if (s == "--log-file") a.log_file = true;
        else if (s == "--reprobe") a.reprobe = true;
        else if (s == "--static-source") a.static_source = true;
        else if (s == "-v") g_verbose = true;
        else if (s == "--help" || s == "-h") { fputs(kUsage, stdout); exit(0); }
        else if (a.scene.empty() && s[0] != '-') a.scene = s;
        else if (a.cmd == "approve" && a.input.empty()) a.input = s;  // approve <kind> <value>
        else { fprintf(stderr, "unknown argument %s\n", s.c_str()); exit(2); }
    }
    return a;
}

int channels_of(const std::string& layout) {
    if (layout == "mono") return 1;
    if (layout == "stereo") return 2;
    if (layout.rfind("5.1", 0) == 0) return 6;
    if (layout.rfind("7.1", 0) == 0) return 8;
    return 0;
}

int encode(rk_context* ctx, const Args& a) {
    rk_scene* scene = nullptr;
    if (rk_scene_load_json(ctx, read_file(a.scene).c_str(), &scene) != RK_OK) {
        fprintf(stderr, "scene: %s\n", rk_context_last_error(ctx));
        return 3;
    }
    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = a.w;
    vi.height = a.h;
    vi.par_num = vi.par_den = 1;
    vi.fps_num = a.fps_n;
    vi.fps_den = a.fps_d;
    vi.timebase_num = a.fps_d;
    vi.timebase_den = a.fps_n;
    vi.field_order = a.field;
    vi.pixel_format = a.pix;
    vi.color_range = color_value("range", a.range);
    vi.color_space = color_value("matrix", a.matrix);
    vi.color_primaries = color_value("primaries", a.primaries);
    vi.color_transfer = color_value("trc", a.trc);
    vi.has_alpha = 0;
    vi.total_frames = a.frames;

    std::vector<rk_audio_info> ai;
    int ch = a.audio == "none" ? 0 : channels_of(a.audio);
    if (ch > 0) {
        int n = a.tracks > 0 ? a.tracks : 1;
        for (int t = 0; t < n; ++t) {
            rk_audio_info x{};
            x.struct_size = sizeof x;
            x.sample_rate = a.rate;
            x.channels = ch;
            x.channel_layout = a.audio.c_str();
            x.planar_float = 1;
            x.track_index = a.tracks > 0 ? t : -1;
            ai.push_back(x);
        }
    }

    std::vector<rk_chapter> chapters;
    std::vector<std::string> titles;
    int64_t dur_us = (int64_t)a.frames * 1000000 * a.fps_d / a.fps_n;
    for (int i = 0; i < a.chapters; ++i) titles.push_back("Chapter " + std::to_string(i + 1));
    for (int i = 0; i < a.chapters; ++i)
        chapters.push_back({sizeof(rk_chapter), dur_us * i / a.chapters, dur_us * (i + 1) / a.chapters, titles[i].c_str()});

    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = scene;
    d.host_output_path = a.out.c_str();
    d.video = a.frames > 0 ? &vi : nullptr;
    d.audio = ai.data();
    d.audio_count = (uint32_t)ai.size();
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();
    d.flags = a.null_out ? RK_EXPORT_NULL_OUTPUT : 0;

    auto t0 = std::chrono::steady_clock::now();
    rk_export* ex = nullptr;
    rk_result r = rk_export_begin(ctx, &d, &ex);
    if (r != RK_OK) {
        fprintf(stderr, "export_begin failed (%d): %s\n", (int)r, ex ? rk_export_last_error(ex) : rk_context_last_error(ctx));
        rk_export_destroy(ex);
        rk_scene_destroy(scene);
        return 4;
    }
    printf("filtergraph:\n%s", rk_export_filtergraph_description(ex));

    synth::VideoBuffer vb;
    rk_video_frame vf;
    std::vector<std::vector<float>> abuf;
    std::vector<const float*> aptr;
    int64_t audio_sent = 0;
    double t_synth = 0, t_push = 0;
    using clk = std::chrono::steady_clock;
    for (int64_t n = 0; n < a.frames && r == RK_OK; ++n) {
        if (n == a.cancel_after) {
            rk_export_cancel(ex);
            break;
        }
        auto s0 = clk::now();
        if (!a.static_source || n == 0) synth::make_video_frame(vi, n, vb, vf);
        else vf.pts = n * ((int64_t)vi.fps_den * vi.timebase_den) / ((int64_t)vi.fps_num * vi.timebase_num);
        auto s1 = clk::now();
        r = rk_export_push_video(ex, &vf);
        t_synth += std::chrono::duration<double>(s1 - s0).count();
        t_push += std::chrono::duration<double>(clk::now() - s1).count();
        int64_t audio_target = (n + 1) * (int64_t)a.rate * a.fps_d / a.fps_n;
        while (r == RK_OK && ch > 0 && audio_sent < audio_target) {
            int cnt = (int)std::min<int64_t>(1024, audio_target - audio_sent);
            synth::make_audio(ch, a.rate, audio_sent, cnt, abuf);
            aptr.clear();
            for (auto& p : abuf) aptr.push_back(p.data());
            for (uint32_t t = 0; t < ai.size() && r == RK_OK; ++t) r = rk_export_push_audio(ex, t, aptr.data(), cnt);
            audio_sent += cnt;
        }
        if ((n + 1) % 120 == 0) {
            rk_progress p{sizeof p};
            rk_export_get_progress(ex, &p);
            fprintf(stderr, "  %lld/%d frames, %.1f fps\n", (long long)p.frames_encoded, a.frames, p.encode_fps);
        }
    }
    rk_result fr = rk_export_finish(ex);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    rk_progress p{sizeof p};
    rk_export_get_progress(ex, &p);
    int rc = 0;
    if (fr == RK_OK && r == RK_OK) {
        printf("OK frames=%lld encode_fps=%.1f wall=%.2fs (synthetic source %.2fs, push incl. back-pressure %.2fs)\n",
               (long long)p.frames_encoded, p.encode_fps, secs, t_synth, t_push);
    } else if (fr == RK_E_CANCELLED || r == RK_E_CANCELLED) {
        printf("CANCELLED after %lld frames\n", (long long)p.frames_encoded);
        rc = 5;
    } else {
        fprintf(stderr, "FAILED: %s\n", rk_export_last_error(ex));
        rc = 6;
    }
    rk_export_destroy(ex);
    rk_scene_destroy(scene);
    return rc;
}


// ---------------------------------------------------------------- self-test

std::atomic<bool> g_cancel{false};

BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_cancel = true;  // finishes the check under way, then writes the zip with what ran
        return TRUE;
    }
    return FALSE;
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::filesystem::path u8path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
std::string u8str(const std::filesystem::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool g_progress_json = false;

void RK_CALL on_selftest_log(void*, rk_log_level level, rk_phase, const char* msg) {
    // Everything goes into the log file; only problems reach the console.
    if (level <= RK_LOG_WARN && !g_progress_json) fprintf(stderr, "  %s\n", msg);
}

void emit(const selftest::json& j) {
    printf("%s\n", j.dump(-1, ' ', false, selftest::json::error_handler_t::replace).c_str());
    fflush(stdout);
}

int self_test() {
    namespace fs = std::filesystem;
    // The arguments as UTF-8: a Desktop or a folder name can hold any letter.
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    if (wargv) {
        for (int i = 2; i < argc; ++i) args.push_back(utf8(wargv[i]));
        LocalFree(wargv);
    }
    bool quick = false, keep = false;
    fs::path out_dir;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--quick") quick = true;
        else if (args[i] == "--keep") keep = true;
        else if (args[i] == "--progress-json") g_progress_json = true;
        else if (args[i] == "--out" && i + 1 < args.size()) out_dir = u8path(args[++i]);
        else {
            fprintf(stderr, "unknown argument %s\n%s", args[i].c_str(), kUsage);
            return 2;
        }
    }
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    if (g_progress_json)  // Reflekt Studio's Stop button writes "stop"
        std::thread([] {
            char line[64];
            while (fgets(line, sizeof line, stdin))
                if (strncmp(line, "stop", 4) == 0) g_cancel = true;
        }).detach();

    rk_context_desc cd{};
    cd.struct_size = sizeof cd;
    cd.abi_version = RK_ABI_VERSION;
    cd.host_name = "Reflekt Self-test";
    cd.log_fn = on_selftest_log;
    cd.log_level = RK_LOG_INFO;
    cd.log_to_file = 1;
    cd.log_retention_days = 14;
    rk_context* ctx = nullptr;
    if (rk_context_create(&cd, &ctx) != RK_OK) {
        const std::string err = ctx ? rk_context_last_error(ctx) : "Reflekt couldn't start (FFmpeg didn't load)";
        if (g_progress_json) emit({{"event", "error"}, {"message", err}});
        else fprintf(stderr, "%s\n", err.c_str());
        rk_context_destroy(ctx);
        return 3;
    }

    // Test files go to the temp folder; earlier runs' leftovers are cleared first.
    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / "Reflekt self-test";
    if (!keep) fs::remove_all(root, ec);
    selftest::Options o;
    o.quick = quick;
    o.keep = keep;
    o.cancel = &g_cancel;
    o.work_dir = root / std::to_string(GetCurrentProcessId());
    fs::create_directories(o.work_dir, ec);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    o.library_dir = fs::path(exe).parent_path().parent_path() / "library";  // {app}\bin\.. \library
    if (!fs::is_directory(o.library_dir, ec)) o.library_dir = u8path(REFLEKT_SOURCE_LIBRARY);  // a build tree

    size_t total = 0, done = 0;
    o.on_event = [&](const selftest::json& e) {
        if (g_progress_json) {
            emit(e);
            return;
        }
        const std::string ev = e.value("event", "");
        if (ev == "plan") {
            total = e["checks"].size();
            printf("Reflekt %s self-test: %zu checks%s\n\n", REFLEKT_VERSION, total, quick ? " (quick run)" : "");
        } else if (ev == "result") {
            const std::string st = e.value("status", "");
            const char* tag = st == "pass" ? "\x1b[32mPASS\x1b[0m" : st == "fail" ? "\x1b[31mFAIL\x1b[0m" : "\x1b[90mskip\x1b[0m";
            printf("[%2zu/%zu] %s %s", ++done, total, tag, e.value("name", "").c_str());
            if (st == "fail") printf(": %s", e.value("detail", "").c_str());
            else if (st == "pass") printf(" (%.1f s)", e.value("seconds", 0.0));
            printf("\n");
            fflush(stdout);
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    const selftest::json system = selftest::system_info(ctx);
    std::vector<std::string> not_run;
    auto results = selftest::run_all(ctx, o, &not_run);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    selftest::json report = selftest::report_json(ctx, results, system, secs, quick);
    if (g_cancel && !not_run.empty()) selftest::mark_stopped(report, not_run);
    if (keep) report["testFiles"] = u8str(o.work_dir);
    else fs::remove_all(o.work_dir, ec);

    if (out_dir.empty()) out_dir = selftest::default_out_dir();
    const fs::path zip = out_dir / u8path(selftest::zip_name(REFLEKT_VERSION));
    const fs::path logs = u8path(rk_store_dir(ctx)) / "logs";
    rk_context_destroy(ctx);  // closes this run's log file, so the zip has all of it
    std::string err;
    const bool saved = selftest::write_zip(zip, report, logs, err);
    const auto& sum = report["summary"];
    if (g_progress_json) {
        selftest::json done_ev = {{"event", "done"}, {"passed", sum["passed"]}, {"failed", sum["failed"]}, {"skipped", sum["skipped"]},
                                  {"total", sum["total"]}, {"seconds", std::round(secs)}, {"stopped", g_cancel.load()}, {"notRun", not_run.size()}};
        if (saved) done_ev["zip"] = u8str(zip);
        else done_ev["error"] = "The results couldn't be saved: " + err;
        emit(done_ev);
    } else {
        printf("\n%d passed, %d failed, %d skipped in %d min %d s\n", sum["passed"].get<int>(), sum["failed"].get<int>(),
               sum["skipped"].get<int>(), (int)secs / 60, (int)secs % 60);
        if (!not_run.empty()) printf("Stopped before the end: %zu check(s) didn't run.\n", not_run.size());
        if (saved) printf("\nThe results are saved in:\n  %s\nPlease send this file to the Reflekt team.\n", u8str(zip).c_str());
        else fprintf(stderr, "\nThe results couldn't be saved: %s\n", err.c_str());
    }
    if (!saved) return 3;
    return sum["failed"].get<int>() > 0 ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    DWORD mode = 0;
    HANDLE herr = GetStdHandle(STD_ERROR_HANDLE);
    if (GetConsoleMode(herr, &mode)) SetConsoleMode(herr, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);

    if (argc >= 2 && std::string(argv[1]) == "self-test") return self_test();
    Args a = parse(argc, argv);
    rk_context_desc cd{};
    cd.struct_size = sizeof cd;
    cd.abi_version = RK_ABI_VERSION;
    cd.host_name = "reflekt-cli";
    cd.ffmpeg_dir = a.ffmpeg_dir.empty() ? nullptr : a.ffmpeg_dir.c_str();
    cd.log_fn = on_log;
    cd.log_level = g_verbose ? RK_LOG_DEBUG : RK_LOG_INFO;
    cd.log_to_file = a.log_file;
    cd.log_retention_days = 14;
    rk_context* ctx = nullptr;
    rk_result r = rk_context_create(&cd, &ctx);
    if (r != RK_OK) {
        fprintf(stderr, "%s\n", ctx ? rk_context_last_error(ctx) : "cannot create context");
        rk_context_destroy(ctx);
        return 1;
    }

    int rc = 0;
    if (a.cmd == "info") {
        printf("%s\n", rk_context_system_info_json(ctx));
    } else if (a.cmd == "caps") {
        const char* j = rk_context_capabilities_json(ctx, a.reprobe);
        if (a.out_json.empty()) printf("%s\n", j);
        else {
            std::ofstream f(u8path(a.out_json), std::ios::binary);
            f << j;
            f.close();
            if (!f) {
                fprintf(stderr, "cannot write %s\n", a.out_json.c_str());
                rc = 3;
            }
        }
    } else if (a.cmd == "hw") {
        auto t0 = std::chrono::steady_clock::now();
        std::string caps = rk_context_capabilities_json(ctx, 1);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const auto catalog = selftest::json::parse(caps, nullptr, false);
        if (!catalog.contains("encoders") || !catalog["encoders"].is_array()) {
            fprintf(stderr, "could not read the encoder list\n");
            rc = 3;
        } else {
            for (const auto& encoder : catalog["encoders"]) {
                if (!encoder.is_object() || !encoder.value("hardware", false)) continue;
                const auto name = encoder.value("name", "");
                const bool usable = encoder.value("usable", false);
                const auto reason = encoder.value("reason", "");
                printf("%-20s %s %s\n", name.c_str(), usable ? "\x1b[32musable\x1b[0m     " : "\x1b[31munavailable\x1b[0m", reason.c_str());
            }
        }
        printf("(capability scan incl. live HW probes: %.0f ms)\n", ms);
    } else if (a.cmd == "validate") {
        rk_scene* s = nullptr;
        if (rk_scene_load_json(ctx, read_file(a.scene).c_str(), &s) != RK_OK) {
            fprintf(stderr, "scene: %s\n", rk_context_last_error(ctx));
            rc = 3;
        } else {
            printf("summary:   %s\nextension: %s\nfindings:  %s\n", rk_scene_summary(s), rk_scene_primary_extension(s), rk_scene_validate_json(s, nullptr, nullptr));
            std::string f = rk_scene_validate_json(s, nullptr, nullptr);
            rc = f.find("\"severity\":\"error\"") != std::string::npos ? 7 : 0;
            rk_scene_destroy(s);
        }
    } else if (a.cmd == "encode") {
        if (a.scene.empty() || (a.out.empty() && !a.null_out)) {
            fputs(kUsage, stderr);
            rc = 2;
        } else {
            rc = encode(ctx, a);
        }
    } else if (a.cmd == "probe") {
        const char* j = rk_media_probe_json(ctx, a.scene.c_str());
        if (!j) {
            fprintf(stderr, "probe: %s\n", rk_context_last_error(ctx));
            rc = 3;
        } else {
            printf("%s\n", j);
        }
    } else if (a.cmd == "transcode") {
        rk_scene* s = nullptr;
        if (a.scene.empty() || a.input.empty() || (a.out.empty() && !a.null_out)) {
            fputs(kUsage, stderr);
            rc = 2;
        } else if (rk_scene_load_json(ctx, read_file(a.scene).c_str(), &s) != RK_OK) {
            fprintf(stderr, "scene: %s\n", rk_context_last_error(ctx));
            rc = 3;
        } else {
            rk_transcode_desc d{sizeof d};
            d.scene = s;
            d.input_path = a.input.c_str();
            d.output_path = a.out.c_str();
            d.flags = a.null_out ? RK_EXPORT_NULL_OUTPUT : 0;
            rk_transcode* t = nullptr;
            auto t0 = std::chrono::steady_clock::now();
            if (rk_transcode_start(ctx, &d, &t) != RK_OK) {
                fprintf(stderr, "transcode: %s\n", rk_context_last_error(ctx));
                rc = 3;
            } else {
                rk_result wr = rk_transcode_wait(t);
                double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                rk_transcode_status st{sizeof st};
                rk_transcode_get_status(t, &st);
                if (wr == RK_OK)
                    printf("transcoded %lld frames in %.2f s (%.1f fps wall clock), %lld bytes\n", (long long)st.frames_encoded, secs,
                           secs > 0 ? st.frames_encoded / secs : 0.0, (long long)st.bytes_written);
                else
                    fprintf(stderr, "transcode failed: %s\n", rk_transcode_last_error(t));
                rc = wr == RK_OK ? 0 : 4;
                rk_transcode_destroy(t);
            }
            rk_scene_destroy(s);
        }
    } else if (a.cmd == "store-save") {
        int64_t rev = 0;
        if (rk_store_save_scene_json(ctx, read_file(a.scene).c_str(), 0, &rev) != RK_OK) {
            fprintf(stderr, "save failed: %s\n", rk_context_last_error(ctx));
            rc = 3;
        } else {
            printf("saved revision %lld into %s\n", (long long)rev, rk_store_dir(ctx));
        }
    } else if (a.cmd == "store-list") {
        printf("%s\n", rk_store_list_json(ctx));
    } else if (a.cmd == "approve") {
        if (a.scene.empty() || a.input.empty()) {
            fputs(kUsage, stderr);
            rc = 2;
        } else if (rk_store_set_destination_trusted(ctx, a.scene.c_str(), a.input.c_str(), 1) != RK_OK) {
            fprintf(stderr, "approve failed: %s\n", rk_context_last_error(ctx));
            rc = 3;
        } else {
            printf("approved %s %s in %s\n", a.scene.c_str(), a.input.c_str(), rk_store_dir(ctx));
        }
    } else {
        fputs(kUsage, stderr);
        rc = 2;
    }
    // Flush redirected output before hardware backends shut down. In particular,
    // a successful "hw" probe can otherwise leave a pipe or file empty on Windows.
    if ((fflush(stdout) != 0 || ferror(stdout)) && rc == 0) {
        fputs("could not write command output\n", stderr);
        rc = 3;
    }
    rk_context_destroy(ctx);
    return rc;
}
