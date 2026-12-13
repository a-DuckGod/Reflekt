// Streaming to a real media server: Reflekt publishes an export over RTMP and SRT
// to MediaMTX, which records what it receives. The recording is then checked:
// it exists, every video frame arrived bit-exact, it decodes cleanly, the codecs
// are right, and the timestamps are evenly spaced with audio and video in sync.
// Reflekt sends a network output at the video's own pace, as a live encoder does:
// a test that hands it frames as fast as it can checks that the server still
// receives them over the video's length (mediamtx.py logs how fast it receives them).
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
#include <fstream>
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

// How the test hands frames to the export.
enum class Feed {
    Live,  // no faster than real time, as a live timeline plays out
    Fast,  // as fast as Reflekt takes them, as a rendered timeline does
};

// How much of a stream the server had received, over time, from the log that
// mediamtx.py keeps of its API's byte counts (seconds, path, bytes; when they grow).
struct Arrival {
    double t;
    uintmax_t bytes;
};
std::vector<Arrival> arrivals(const std::string& stream_path) {
    std::vector<Arrival> out;
    std::ifstream in(upath(env("REFLEKT_STREAM_ARRIVALS")));
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string t, name, bytes;
        if (std::getline(f, t, '\t') && std::getline(f, name, '\t') && std::getline(f, bytes) && name == stream_path)
            out.push_back({std::stod(t), std::stoull(bytes)});
    }
    return out;
}

void publish_and_check(const StreamCase& c, Feed feed = Feed::Live) {
    constexpr int kFrames = 300, kFps = 30;  // 10 s
    constexpr double kLength = kFrames / (double)kFps;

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
    if (feed == Feed::Live)
        o.frame = [t0](const rk_stream_info&, int64_t n, rk_video_frame&) {
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(n * 1000000 / kFps));
        };
    auto r = encode(j, local, o);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    MESSAGE(c.url << ": export took " << took << " s");
    REQUIRE_MESSAGE(r.begin == RK_OK, r.error);
    REQUIRE_MESSAGE(r.finish == RK_OK, r.error);

    // Stream received: the server recorded it, in one piece.
    auto files = wait_for_recording(c.stream_path);
    REQUIRE_MESSAGE(files.size() == 1, "recordings found for " << c.stream_path << ": " << files.size());
    auto rec = files[0].u8string();
    std::string recording(rec.begin(), rec.end());

    if (feed == Feed::Fast) {
        // Sent at real-time pace: the export lasts as long as the video, and the server
        // receives the stream over that time (from its first bytes to its last), not in
        // a burst. Reflekt sends up to 0.5 s ahead to start with.
        auto got = arrivals(c.stream_path);
        REQUIRE_MESSAGE(!got.empty(), "the server's byte counts for " << c.stream_path << " weren't logged");
        uintmax_t total = 0;
        for (auto& s : got) total = std::max(total, s.bytes);
        auto reached = [&](double share) {  // when the server had received this share of it
            for (auto& s : got)
                if (s.bytes >= share * total) return s.t;
            return got.back().t;
        };
        // Its second half: the server lists a stream's byte count only once it has worked
        // out the tracks, which for RTMP takes a second or two, so the start is not timed.
        const double second_half = reached(1.0) - reached(0.5);
        MESSAGE("the server received the second half of the stream over " << second_half << " s");
        CHECK_MESSAGE(took > kLength - 1.5, "the export took " << took << " s for " << kLength << " s of video");
        CHECK_MESSAGE(second_half > kLength / 2 - 1.5, "the server received the second half of the stream in " << second_half << " s");
        CHECK_MESSAGE(second_half < kLength / 2 + 1.5, "the server received the second half of the stream over " << second_half << " s");
    }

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
    // as soon as the stream closes, which can cut the last packets it had yet to write,
    // and an MPEG-TS receiver can't finish the final packet because nothing follows it.
    // That's at most kTail.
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
    CHECK_MESSAGE(audio_end > kLength - kTail, "audio ends at " << audio_end << " s");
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

// A rendered timeline hands Reflekt frames much faster than real time. Reflekt still
// sends them at the video's own pace: sent as fast as they were encoded, a 10 s export
// reached the server in about a second, and MediaMTX (like other live servers) took a
// stream that ran ahead of the clock as broken and kept only about 5 s of it.
TEST_CASE("streaming server: a rendered export (frames faster than real time) is sent at real-time pace over RTMP") {
    if (!have_server()) return;
    auto path = unique_path("rtmp-fast");
    publish_and_check({env("REFLEKT_STREAM_RTMP") + "/" + path, path, "flv", "libx264",
                       {{"preset", "veryfast"}, {"g", "60"}}, "h264"},
                      Feed::Fast);
}

TEST_CASE("streaming server: a rendered export (frames faster than real time) is sent at real-time pace over SRT") {
    if (!have_server()) return;
    auto path = unique_path("srt-fast");
    publish_and_check({env("REFLEKT_STREAM_SRT") + "?streamid=publish:" + path + "&pkt_size=1316", path, "mpegts",
                       "libx264", {{"preset", "veryfast"}, {"g", "60"}}, "h264"},
                      Feed::Fast);
}

// No server needed: UDP sends whether anyone listens or not.
namespace {
struct Timed {
    double took = 0;        // the whole export, seconds
    double last_frame = 0;  // when the last frame handed over was made
};
Timed timed_udp_export(const std::string& name, json net, int frames, int cancel_after = -1) {
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac", {});
    node(j, "mux2", "muxer", {{"format", "mpegts"}});
    net["url"] = "udp://127.0.0.1:45999?pkt_size=1316";
    node(j, "net", "output.network", net);
    link(j, "venc", "mux2", "in0");
    link(j, "aenc", "mux2", "in1");
    link(j, "mux2", "net");
    approve(j);
    EncodeOpts o;
    o.frames = frames;  // 320x180, 30 fps
    o.cancel_after = cancel_after;
    auto t0 = std::chrono::steady_clock::now();
    Timed t;
    o.frame = [&](const rk_stream_info&, int64_t, rk_video_frame&) {
        t.last_frame = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    auto r = encode(j, out_path(name), o);
    t.took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    MESSAGE(name << ": export took " << t.took << " s, the last frame was made at " << t.last_frame << " s");
    CHECK_MESSAGE(r.begin == RK_OK, r.error);
    if (cancel_after < 0) {
        CHECK_MESSAGE(r.finish == RK_OK, r.error);
        CHECK(r.frames == frames);
    }
    return t;
}
}  // namespace

TEST_CASE("network output: sent at real-time pace by default, as fast as it encodes with realtime off") {
    // 4 s of video, handed over as fast as Reflekt takes it. The stream doesn't make the
    // export fail, so its queue being full on purpose mustn't drop it or block the file.
    const double paced = timed_udp_export("udp-paced.mkv", {}, 120).took;
    CHECK_MESSAGE(paced > 3.0, "a 4 s export with a real-time network output took " << paced << " s");
    CHECK(ffprobe(out_path("udp-paced.mkv"))["streams"][0]["nb_read_frames"] == "120");
    const double fast = timed_udp_export("udp-fast.mkv", {{"realtime", false}}, 120).took;
    CHECK_MESSAGE(fast < paced - 1.5, "with realtime off the export took " << fast << " s (paced: " << paced << " s)");
}

TEST_CASE("network output: cancelling a real-time export doesn't wait for the stream to catch up") {
    // 60 s of video, cancelled once 300 frames (10 s) are in. By then Reflekt holds about
    // 3 s of the stream it hasn't sent, which a cancel drops at once instead of sending.
    auto t = timed_udp_export("udp-cancel.mkv", {{"failExportOnError", true}}, 1800, 300);
    CHECK_MESSAGE(t.took - t.last_frame < 1.5, "the export ended " << t.took - t.last_frame << " s after its last frame");
}
