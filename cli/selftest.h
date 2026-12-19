// The tester self-test: Reflekt makes its own short clips, encodes them through the same
// engine Premiere Pro and Media Encoder use (the C ABI), with every encoder this PC has,
// the built-in presets and the features testers ask about, then checks each file it wrote.
// The results, a description of the PC and Reflekt's logs go into one zip to send in.
//
//   reflekt-cli self-test [--quick] [--out DIR] [--keep] [--progress-json]
//
// Only the C ABI and the synthetic sources are used, so the same code runs in reflekt-cli
// (where Studio's Self-test button starts it) and in the unit tests.
#pragma once

#include <nlohmann/json.hpp>
#include <reflekt/reflekt.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace selftest {

using json = nlohmann::ordered_json;

enum class Status { Pass, Fail, Skipped };
const char* status_name(Status s);  // "pass" | "fail" | "skipped"

// What a check's output must look like. Unset fields aren't checked.
struct Expect {
    std::string video_codec;           // ffprobe codec name ("h264", "hevc", "av1", "prores"...); "" = no video
    int width = 0, height = 0;
    double fps = 0;
    long long frames = -1;             // decoded video frames
    std::string pix_fmt;
    int audio_streams = -1;
    std::string audio_codec;
    int audio_channels = 0;
    std::vector<std::string> audio_languages;
    int chapters = -1;
    std::vector<std::string> chapter_titles;
    double duration = 0;               // seconds; 0 = from the frames and frame rate
    double max_size_mb = 0;            // the file stays at or under this (MB = 1,000,000 bytes)
    double min_size_mb = 0;            // ... and used its budget
    std::optional<double> lufs;        // integrated loudness target, within 1.5 LU
    // Odd sizes: a failure passes when its message names the size (the user learns why).
    std::string readable_error_mentions;
};

struct Check {
    std::string id, group, name;
    json scene;
    int width = 1920, height = 1080, fps_num = 60000, fps_den = 1001, frames = 120;
    rk_pixel_format pix = RK_PIX_BGRA8;
    bool video = true;
    std::string audio_layout = "stereo";  // "" = no audio
    int audio_tracks = 0;                  // 0 = one master mix
    int chapters = 0;
    std::string file;                      // output path relative to the work folder (UTF-8, '/')
    Expect expect;
    std::string skip_reason;               // set: the check is skipped, with this reason
    // Reflekt Transcode in a batch: `batch` clips are exported with `scene`, then each goes
    // through `transcode_scene`; `expect` describes the transcoded files.
    int batch = 0;
    json transcode_scene;
};

struct Result {
    std::string id, group, name;
    Status status = Status::Fail;
    double seconds = 0;
    std::string detail;   // what failed, why it was skipped, or what passed (one line)
    std::string encoder;  // the encoder that ran, when it differs from the preset's or is worth saying
    json measured = json::object();
};

struct Options {
    std::filesystem::path work_dir;     // encodes go here (removed afterwards unless kept)
    std::filesystem::path library_dir;  // built-in presets; empty = none
    bool quick = false;                 // presets at 360 lines, fewer frames, no 4K
    bool keep = false;                  // keep encoded test files in work_dir
    std::function<void(const json&)> on_event;  // progress: {"event":"plan"|"start"|"result",...}
    const std::atomic<bool>* cancel = nullptr;
};

// The encoders FFmpeg has here: name -> {hardware, usable, reason, codec, pixelFormats}.
json encoders(rk_context* ctx);

// Every check, the ones that can't run here marked skipped.
std::vector<Check> plan(rk_context* ctx, const Options& o);
Result run_check(rk_context* ctx, const Check& c, const Options& o);
// plan + run_check for each, reporting progress; the results in plan order. When the run
// is stopped, not_run (if given) gets the names of the checks that didn't run.
std::vector<Result> run_all(rk_context* ctx, const Options& o, std::vector<std::string>* not_run = nullptr);

// ---- the report ----
// A description of the PC: the core's (CPU, RAM, GPUs, FFmpeg) plus, on Windows, the Windows
// release, graphics drivers, Adobe apps and whether the exporter is installed.
json system_info(rk_context* ctx);
json report_json(rk_context* ctx, const std::vector<Result>& results, const json& system, double seconds, bool quick);
std::string summary_text(const json& report);
// Marks a report as stopped before the end, with the checks that never ran.
void mark_stopped(json& report, const std::vector<std::string>& not_run);

// Replaces the user's profile folder (and its short 8.3 form, and with / or JSON's \\) with
// %USERPROFILE%, so no user name is left in what goes into the zip.
std::string redact(const std::string& text, const std::vector<std::string>& profile_dirs);
std::vector<std::string> profile_dirs();

// Writes report.json, summary.txt, system.json and the logs (redacted, newest first, at most
// `max_log_bytes` in all) into a zip at `zip_path`.
bool write_zip(const std::filesystem::path& zip_path, const json& report, const std::filesystem::path& logs_dir,
               std::string& err, size_t max_log_bytes = 20u << 20);

// Where the zip goes by default: the Desktop (or the home folder when there is none).
std::filesystem::path default_out_dir();
std::string zip_name(const std::string& version);  // "Reflekt self-test 0.3.3 2026-12-14 1540.zip"

}  // namespace selftest
