// Shared test helpers: one FFmpeg-loaded context, scene builders, an encode
// runner that drives the public C ABI with synthetic input, and ffprobe.
#pragma once

#include <nlohmann/json.hpp>
#include <reflekt/reflekt.h>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#ifndef _WIN32
#include <cstdio>
#include <string>
// The tests open files with Windows' wide-character call; on POSIX a path is already bytes.
inline FILE* _wfopen(const char* path, const wchar_t* mode) {
    std::string m;
    for (const wchar_t* c = mode; *c; ++c) m += (char)*c;
    return fopen(path, m.c_str());
}
#endif

namespace th {

using json = nlohmann::ordered_json;

rk_context* ctx();  // created once; FAILs the test run if FFmpeg can't load
std::filesystem::path out_dir();
std::string out_path(const std::string& name);  // UTF-8 path in the test output dir

// ---- scene builders ----
json scene(const std::string& name = "test");
json& node(json& s, const std::string& id, const std::string& type, json data);
void link(json& s, const std::string& from, const std::string& to, const std::string& to_pin = "in");
// Input -> encoder -> muxer(in0) -> file, plus optional audio input -> encoder -> muxer(in1).
json simple_scene(const std::string& venc, json vdata, const std::string& muxer, const std::string& aenc = "",
                  json adata = json::object());

// ---- encoding ----
struct EncodeOpts {
    int width = 320, height = 180, fps_num = 30, fps_den = 1, frames = 30;
    rk_pixel_format pix = RK_PIX_BGRA8;
    rk_field_order field = RK_FIELD_PROGRESSIVE;
    int color_range = 0, color_space = 0, color_primaries = 0, color_transfer = 0;
    std::string audio_layout = "stereo";  // "" = no audio
    int audio_tracks = 0;                 // 0 = one master mix (track_index -1)
    int sample_rate = 48000;
    int chapters = 0;
    int cancel_after = -1;
    uint32_t flags = 0;
    // Called for each video frame after the synthetic pattern is made: may point the frame's
    // planes at the test's own pixels (kept alive by the test until encode() returns).
    std::function<void(const rk_stream_info&, int64_t n, rk_video_frame&)> frame;
};
struct EncodeResult {
    rk_result begin = RK_OK, push = RK_OK, finish = RK_OK;
    std::string error, filtergraph;
    long long frames = 0;
    int video_threads = 0;  // actual count after avcodec_open2
};
EncodeResult encode(const json& scene, const std::string& out, const EncodeOpts& o = {});
// Approves on the test store every network URL, output file name and attachment the scene names.
void approve(const json& scene);

// ---- inspection ----
json ffprobe(const std::string& path);  // streams + format + chapters, with frame counts
std::string run(const std::string& cmdline);
std::vector<json> findings(const json& scene);
bool has_finding(const std::vector<json>& f, const std::string& code, const std::string& severity = "");
std::string md5_file(const std::string& path);
bool usable_encoder(const std::string& name);

// ---- built-in presets (library/) ----
std::vector<std::string> library_files();  // file names, sorted
json library_scene(const std::string& file);

// Pretends this PC has other graphics cards: while alive, the hardware probe says every
// NVENC/AMF/Quick Sync H.264, HEVC and AV1 encoder can't run, except those in `usable`.
// The real answers come back when it goes. GitHub's runners have no GPU, so this is how
// the tests reach the fallback paths for each vendor.
class FakeHardware {
public:
    explicit FakeHardware(const std::vector<std::string>& usable = {});
    ~FakeHardware();
    FakeHardware(const FakeHardware&) = delete;
    FakeHardware& operator=(const FakeHardware&) = delete;

private:
    // name -> the probe's cached (usable, reason) before, or nothing when it had none
    std::map<std::string, std::optional<std::pair<bool, std::string>>> saved_;
};

}  // namespace th
