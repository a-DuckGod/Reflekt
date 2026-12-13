// Streaming to a real media server: Reflekt publishes an export over RTMP and SRT
// to MediaMTX, which records what it receives. The recording is then checked:
// it exists, every video frame arrived bit-exact, it decodes cleanly, the codecs
// are right, and the timestamps are evenly spaced with audio and video in sync.
//
// The server is started by tests/streaming/mediamtx.py, which sets
// REFLEKT_STREAM_RTMP, REFLEKT_STREAM_SRT and REFLEKT_STREAM_RECORDINGS.
// Without them these tests are skipped.
#include "helpers.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <thread>

using namespace th;
namespace fs = std::filesystem;

namespace {

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

fs::path upath(const std::string& p) { return fs::path(std::u8string(p.begin(), p.end())); }

// A stream path no earlier run used, so an old recording is never checked.
std::string unique_path(const std::string& base) {
    auto t = std::chrono::steady_clock::now().time_since_epoch().count();
    return base + "-" + std::to_string(t % 1000000000);
}

// Waits until the server has written the stream's recording and stopped growing it
// (it finishes the file when the publisher disconnects). Returns the files found.
std::vector<fs::path> wait_for_recording(const std::string& stream_path) {
    fs::path dir = upath(env("REFLEKT_STREAM_RECORDINGS")) / stream_path;
    std::vector<fs::path> files;
    uintmax_t last_total = 0;
    int stable = 0;
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < end) {
        files.clear();
        uintmax_t total = 0;
        std::error_code ec;
        if (fs::is_directory(dir, ec))
            for (auto& e : fs::directory_iterator(dir, ec))
                if (e.is_regular_file()) {
                    files.push_back(e.path());
                    total += e.file_size(ec);
                }
        stable = (total > 0 && total == last_total) ? stable + 1 : 0;
        last_total = total;
        if (stable >= 6) break;  // ~1.5 s without growing
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::sort(files.begin(), files.end());
    return files;
}

struct Frame {
    double t;  // presentation time, seconds
    std::string md5;
};

// Each decoded video frame's time and MD5, in presentation order.
std::vector<Frame> video_frames(const std::string& path) {
    std::string out = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + path + "\" -map 0:v:0 -f framemd5 -");
    std::vector<Frame> frames;
    double tb = 0;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        int num = 0, den = 0;
        if (sscanf(line.c_str(), "#tb 0: %d/%d", &num, &den) == 2 && den) tb = (double)num / den;
        if (line.empty() || line[0] == '#') continue;
        // stream, dts, pts, duration, size, hash
        std::vector<std::string> f;
        std::istringstream fields(line);
        for (std::string x; std::getline(fields, x, ',');) f.push_back(x.substr(std::min(x.find_first_not_of(' '), x.size())));
        if (f.size() == 6) frames.push_back({std::stoll(f[2]) * tb, f[5]});
    }
    return frames;
}

// Presentation times (seconds) of the decoded frames of the file's first stream of a kind.
std::vector<double> frame_times(const std::string& path, const std::string& kind) {
    std::string out = run("\"" REFLEKT_FFPROBE "\" -v error -select_streams " + kind +
                          ":0 -show_entries frame=pts_time -of csv=p=0 \"" + path + "\"");
    std::vector<double> t;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ',' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line != "N/A") t.push_back(std::stod(line));
    }
    return t;
}

const json* stream_of(const json& probe, const std::string& kind) {
    if (!probe.contains("streams")) return nullptr;
    for (auto& s : probe["streams"])
        if (s.value("codec_type", "") == kind) return &s;
    return nullptr;
}

struct StreamCase {
    std::string url;          // where Reflekt publishes
    std::string stream_path;  // the server's name for it (its recordings folder)
    std::string muxer;        // flv for RTMP, mpegts for SRT
    std::string venc;
    json vopts;
    std::string vcodec;  // codec_name ffprobe should report
};

// Hands frames to the export no faster than real time, as a live timeline plays out.
// Reflekt sends what it is given as fast as it encodes it, and a live server reads a
// stream that runs ahead of the clock as broken: MediaMTX restarts its recording once
// the stream is 5 s ahead (see the known-issue test at the end).
void publish_and_check(const StreamCase& c, bool realtime = true) {
    constexpr int kFrames = 300, kFps = 30;  // 10 s

    // The export writes a local file and publishes the same encode to the server.
    auto j = simple_scene(c.venc, {{"options", c.vopts}}, "matroska", "aac", {{"options", {{"b", "128k"}}}});
    node(j, "mux2", "muxer", {{"format", c.muxer}});
    node(j, "net", "output.network", {{"url", c.url}, {"failExportOnError", true}});
    link(j, "venc", "mux2", "in0");
    link(j, "aenc", "mux2", "in1");
    link(j, "mux2", "net");
    approve(j);

    auto local = out_path(c.stream_path + ".mkv");
    EncodeOpts o;
    o.width = 640;
    o.height = 360;
    o.fps_num = kFps;
    o.frames = kFrames;
    auto t0 = std::chrono::steady_clock::now();
    if (realtime)
        o.frame = [t0](const rk_stream_info&, int64_t n, rk_video_frame&) {
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(n * 1000000 / kFps));
        };
    auto r = encode(j, local, o);
    MESSAGE(c.url << ": export took " << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() << " s");
    REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);

    // Stream received: the server recorded it, in one piece.
    auto files = wait_for_recording(c.stream_path);
    REQUIRE_MESSAGE(files.size() == 1, "recordings found for " << c.stream_path << ": " << files.size());
    auto rec = files[0].u8string();
    std::string recording(rec.begin(), rec.end());

    // Correct codecs.
    auto p = ffprobe(recording);
    const json* v = stream_of(p, "video");
    const json* a = stream_of(p, "audio");
    REQUIRE(v);
    REQUIRE(a);
    CHECK((*v)["codec_name"] == c.vcodec);
    CHECK((*v)["width"] == 640);
    CHECK((*v)["height"] == 360);
    CHECK((*a)["codec_name"] == "aac");
    CHECK((*a)["sample_rate"] == "48000");
    CHECK((*a)["channels"] == 2);

    // Playable: it decodes from start to end; -xerror stops FFmpeg at the first error
    // (printed to the test log), which leaves out the marker.
    auto decoded = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -xerror -i \"" + recording + "\" -f null - && echo DECODED_OK");
    CHECK_MESSAGE(decoded.find("DECODED_OK") != std::string::npos, "the recording didn't decode cleanly");

    // Every video frame arrived bit-exact and on time: the frame shown at n/30 s is the
    // local file's frame n. The one allowance is the very end: the server stops recording
    // as soon as the stream closes, which can cut the last packets it had yet to write
    // (the encoder hands over its last frames all at once), and an MPEG-TS receiver can't
    // finish the final packet because nothing follows it. That's at most kTail.
    constexpr double kTail = 0.3;
    auto sent = video_frames(local);
    auto got = video_frames(recording);
    REQUIRE(sent.size() == (size_t)kFrames);
    REQUIRE(got.size() > 0);
    std::vector<bool> seen(kFrames, false);
    int wrong = 0, early = 0;
    double worst = 0;
    for (auto& f : got) {
        double at = f.t - got.front().t;
        long n = std::lround(at * kFps);
        worst = std::max(worst, std::abs(at - n / (double)kFps));
        if (n < 0 || n >= kFrames || seen[n]) {
            ++wrong;
            continue;
        }
        seen[n] = true;
        if (f.md5 != sent[n].md5) ++wrong;
    }
    int missing = 0;
    for (int n = 0; n < kFrames; ++n)
        if (!seen[n]) {
            ++missing;
            if (n < kFrames - kTail * kFps) ++early;  // lost before the ending
        }
    MESSAGE("video: " << got.size() << " of " << kFrames << " frames recorded, " << missing << " missing at the end");
    CHECK_MESSAGE(wrong == 0, wrong << " recorded frames differ from the local file or are out of place");
    CHECK_MESSAGE(early == 0, early << " frames are missing before the last " << kTail << " s");
    // Timestamps: on the 1/30 s grid, with no drift. RTMP carries milliseconds.
    CHECK_MESSAGE(worst < 0.0015, "frame times are off the 1/30 s grid by up to " << worst << " s");

    // Audio: no gaps, starts with the video (within one AAC frame), and lasts as long.
    constexpr double kAac = 1024.0 / 48000;
    auto at = frame_times(recording, "a");
    auto vt = frame_times(recording, "v");  // the same clock as at (framemd5 shifts its times)
    REQUIRE(at.size() > 2);
    REQUIRE(!vt.empty());
    double gap = 0;
    for (size_t i = 1; i < at.size(); ++i) gap = std::max(gap, at[i] - at[i - 1]);
    CHECK_MESSAGE(gap < kAac + 0.0015, "audio has a gap of " << gap * 1000 << " ms");
    CHECK_MESSAGE(std::abs(at.front() - vt.front()) < kAac + 0.002,
                  "audio starts " << (at.front() - vt.front()) * 1000 << " ms after the video");
    double audio_end = at.back() + kAac - vt.front();
    CHECK_MESSAGE(audio_end > kFrames / (double)kFps - kTail, "audio ends at " << audio_end << " s");
}

bool have_server() {
    if (env("REFLEKT_STREAM_RECORDINGS").empty()) {
        MESSAGE("no streaming server (run under tests/streaming/mediamtx.py); skipped");
        return false;
    }
    return true;
}

}  // namespace

TEST_CASE("streaming server: H.264 + AAC published over RTMP arrives whole and in time") {
    if (!have_server()) return;
    auto path = unique_path("rtmp-h264");
    // veryfast keeps B-frames, so composition-time offsets have to survive FLV and the server.
    publish_and_check({env("REFLEKT_STREAM_RTMP") + "/" + path, path, "flv", "libx264",
                       {{"preset", "veryfast"}, {"g", "60"}}, "h264"});
}

TEST_CASE("streaming server: H.264 + AAC published over SRT arrives whole and in time") {
    if (!have_server()) return;
    auto path = unique_path("srt-h264");
    publish_and_check({env("REFLEKT_STREAM_SRT") + "?streamid=publish:" + path + "&pkt_size=1316", path, "mpegts",
                       "libx264", {{"preset", "veryfast"}, {"g", "60"}}, "h264"});
}

TEST_CASE("streaming server: HEVC + AAC published over RTMP (enhanced FLV) arrives whole and in time") {
    if (!have_server()) return;
    if (!usable_encoder("libx265")) {
        MESSAGE("libx265 not in this FFmpeg; skipped");
        return;
    }
    auto path = unique_path("rtmp-hevc");
    publish_and_check({env("REFLEKT_STREAM_RTMP") + "/" + path, path, "flv", "libx265",
                       {{"preset", "ultrafast"}, {"x265-params", "keyint=60:log-level=error"}}, "hevc"});
}

TEST_CASE("streaming server: HEVC + AAC published over SRT arrives whole and in time") {
    if (!have_server()) return;
    if (!usable_encoder("libx265")) {
        MESSAGE("libx265 not in this FFmpeg; skipped");
        return;
    }
    auto path = unique_path("srt-hevc");
    publish_and_check({env("REFLEKT_STREAM_SRT") + "?streamid=publish:" + path + "&pkt_size=1316", path, "mpegts",
                       "libx265", {{"preset", "ultrafast"}, {"x265-params", "keyint=60:log-level=error"}}, "hevc"});
}

// Known issue: a network output sends the export as fast as it is encoded, not at the
// speed of the video, so a 10 s export reaches the server in about a second. MediaMTX
// (like other live servers) treats a stream that runs ahead of the clock as broken and
// restarts its recording, so only about 5 s of it are kept. may_fail keeps CI green
// until network outputs are paced to real time; then this passes, and may_fail can go.
TEST_CASE("streaming server: an export faster than real time arrives whole (known issue: it doesn't yet)" *
          doctest::may_fail()) {
    if (!have_server()) return;
    auto path = unique_path("rtmp-fast");
    publish_and_check({env("REFLEKT_STREAM_RTMP") + "/" + path, path, "flv", "libx264",
                       {{"preset", "veryfast"}, {"g", "60"}}, "h264"},
                      false);
}
