// Reflekt Transcode engine: real media files in, the same export path out.
#include "helpers.h"

#include <doctest/doctest.h>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <fstream>
#include <thread>

using namespace th;
namespace fs = std::filesystem;

namespace {

// A source file made by the reference ffmpeg.exe (not by Reflekt).
std::string make_source(const std::string& name, const std::string& args) {
    auto p = out_path(name);
    run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y " + args + " \"" + p + "\"");
    return p;
}

// Decoded-content hash of one stream (independent of container and codec).
std::string content_md5(const std::string& file, const std::string& map, const std::string& extra = "") {
    std::string out = run("\"" REFLEKT_FFMPEG_EXE "\" -v error -i \"" + file + "\" -map " + map + " " + extra + " -f md5 -");
    auto pos = out.find("MD5=");
    return pos == std::string::npos ? out : out.substr(pos, 36);
}

struct Result {
    rk_result r = RK_OK;
    std::string error;
    rk_transcode_status status{sizeof(rk_transcode_status)};
};

Result transcode(const json& scene_json, const std::string& in, const std::string& out, bool cancel_early = false, uint32_t flags = 0) {
    Result res;
    rk_scene* sc = nullptr;
    REQUIRE(rk_scene_load_json(ctx(), scene_json.dump().c_str(), &sc) == RK_OK);
    rk_transcode_desc d{sizeof d};
    d.scene = sc;
    d.input_path = in.c_str();
    d.output_path = out.c_str();
    d.flags = flags;
    rk_transcode* t = nullptr;
    REQUIRE(rk_transcode_start(ctx(), &d, &t) == RK_OK);
    rk_scene_destroy(sc);  // the job keeps its own copy
    if (cancel_early) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        rk_transcode_cancel(t);
    }
    res.r = rk_transcode_wait(t);
    res.error = rk_transcode_last_error(t);
    rk_transcode_get_status(t, &res.status);
    // Older clients know the pass counters but not the GPU field.
    rk_transcode_status old{offsetof(rk_transcode_status, gpu_decode)};
    old.gpu_decode = -1;
    rk_transcode_get_status(t, &old);
    CHECK(old.pass == res.status.pass);
    CHECK(old.passes == res.status.passes);
    CHECK(old.gpu_decode == -1);
    rk_transcode_destroy(t);
    return res;
}

}  // namespace

TEST_CASE("transcode: FFV1 10-bit 4:2:2 + 5.1 PCM -> FFV1 + FLAC is bit-exact, keeps format, layout, chapters") {
    auto meta = out_path("tc-chapters.txt");
    {
        std::string ffmeta = ";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=1000\ntitle=One\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=1000\nEND=2000\ntitle=Two\n";
        FILE* f = _wfopen(fs::path(std::u8string(meta.begin(), meta.end())).c_str(), L"wb");
        REQUIRE(f);
        fwrite(ffmeta.data(), 1, ffmeta.size(), f);
        fclose(f);
    }
    auto src = make_source("tc-src.mkv",
                           "-f lavfi -i testsrc2=size=320x180:rate=30 -f lavfi -i \"sine=frequency=440:sample_rate=48000\" -i \"" + meta +
                               "\" -map 0:v -map 1:a -map_metadata 2 -map_chapters 2 -t 2 -c:v ffv1 -pix_fmt yuv422p10le "
                               "-c:a pcm_s24le -af \"pan=5.1|FL=c0|FR=0.5*c0|FC=0.25*c0|LFE=0.1*c0|BL=0.7*c0|BR=0.3*c0\"");

    std::string probe = rk_media_probe_json(ctx(), src.c_str());
    json p = json::parse(probe);
    CHECK(p["video"]["pixelFormat"] == "yuv422p10le");
    CHECK(p["video"]["bitDepth"] == 10);
    CHECK(p["audio"].size() == 1);
    CHECK(p["audio"][0]["channels"] == 6);
    CHECK(p["chapters"].size() == 2);

    auto j = simple_scene("ffv1", json::object(), "matroska", "flac");
    auto out = out_path("tc-out.mkv");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.state == RK_TRANSCODE_DONE);
    CHECK(r.status.fraction == doctest::Approx(1.0));
    CHECK(r.status.frames_encoded == 60);
    CHECK(r.status.bytes_written == (int64_t)fs::file_size(fs::path(std::u8string(out.begin(), out.end()))));

    auto o = ffprobe(out);
    CHECK(o["streams"][0]["pix_fmt"] == "yuv422p10le");  // not squeezed to 4:2:0
    CHECK(o["streams"][1]["channel_layout"] == "5.1");
    CHECK(o["chapters"].size() == 2);
    CHECK(o["chapters"][1]["tags"]["title"] == "Two");
    // Lossless in, lossless out: decoded content identical.
    CHECK(content_md5(out, "0:v") == content_md5(src, "0:v"));
    CHECK(content_md5(out, "0:a", "-c:a pcm_s32le") == content_md5(src, "0:a", "-c:a pcm_s32le"));
}

TEST_CASE("transcode: an expanded output path cannot overwrite its own input") {
    auto src = make_source("tc-original.mkv", "-f lavfi -i testsrc2=size=160x90:rate=25 -t 0.5 -c:v ffv1");
    const auto before = md5_file(src);
    REQUIRE_FALSE(before.empty());
    auto j = simple_scene("ffv1", json::object(), "matroska");
    j["nodes"][3]["data"]["filename"] = "{host_dir}/tc-original.mkv";
    auto r = transcode(j, src, out_path("tc-different.mkv"));
    CHECK(r.status.state == RK_TRANSCODE_FAILED);
    CHECK(r.error.find("input file") != std::string::npos);
    CHECK(md5_file(src) == before);
}

TEST_CASE("transcode: 7.1.4 PCM keeps all twelve channels") {
    auto src = make_source("tc-12ch.wav", "-f lavfi -i \"aevalsrc=0.1|0|0|0|0|0|0|0|0.2|0.3|0.4|0.5:c=7.1.4:s=48000:d=0.25\" -c:a pcm_s16le");
    auto j = simple_scene("libx264", json::object(), "matroska", "pcm_s16le");
    auto out = out_path("tc-12ch.mkv");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(ffprobe(out)["streams"][0]["channels"] == 12);
    CHECK(content_md5(out, "0:a") == content_md5(src, "0:a"));
}

TEST_CASE("transcode: H.264 source through a libx264 + AAC scene") {
    auto src = make_source("tc-h264.mp4", "-f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=sample_rate=44100 -t 3 "
                                          "-c:v libx264 -preset ultrafast -pix_fmt yuv420p -c:a aac");
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "mp4", "aac");
    auto out = out_path("tc-h264-out.mp4");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    auto o = ffprobe(out);
    CHECK(o["streams"][0]["codec_name"] == "h264");
    CHECK(o["streams"][0]["width"] == 640);
    CHECK(std::stoll(o["streams"][0]["nb_read_frames"].get<std::string>()) == 75);
    CHECK(o["streams"][1]["codec_name"] == "aac");
    CHECK(o["streams"][1]["sample_rate"] == "44100");
}

TEST_CASE("transcode: audio that changes rate and channels mid-file keeps the declared format and length") {
    // Three MPEG-TS pieces joined byte for byte (like a TV recording across a programme
    // change): 2 s of 48 kHz stereo, 2 s of 44.1 kHz stereo, 2 s of 48 kHz mono.
    auto piece = [](const std::string& name, int rate, int channels, int offset) {
        return make_source(name, "-f lavfi -i testsrc2=size=320x180:rate=25 -f lavfi -i sine=frequency=440:sample_rate=" + std::to_string(rate) +
                                     " -t 2 -c:v mpeg2video -c:a mp2 -ac " + std::to_string(channels) + " -output_ts_offset " +
                                     std::to_string(offset) + " -f mpegts");
    };
    auto a = piece("tc-switch-a.ts", 48000, 2, 0);
    auto b = piece("tc-switch-b.ts", 44100, 2, 2);
    auto c = piece("tc-switch-c.ts", 48000, 1, 4);
    auto src = out_path("tc-switch.ts");
    {
        std::ofstream joined(fs::path(std::u8string(src.begin(), src.end())), std::ios::binary);
        for (auto& part : {a, b, c}) joined << std::ifstream(fs::path(std::u8string(part.begin(), part.end())), std::ios::binary).rdbuf();
    }
    auto out = out_path("tc-switch-out.mkv");
    auto r = transcode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "flac"), src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    auto o = ffprobe(out);
    CHECK(o["streams"][1]["sample_rate"] == "48000");
    CHECK(o["streams"][1]["channels"] == 2);
    // Length of the audio: end of its last packet. Played at the declared rate without
    // resampling, the 44.1 kHz part would come out 8% short (and pitched up).
    std::string packets = run("\"" REFLEKT_FFPROBE "\" -v error -select_streams a:0 -show_entries packet=pts_time,duration_time -of csv=p=0 \"" + out + "\"");
    auto last = packets.find_last_not_of("\r\n ");
    REQUIRE(last != std::string::npos);
    auto line_start = packets.find_last_of('\n', last);
    std::string line = packets.substr(line_start == std::string::npos ? 0 : line_start + 1, last + 1 - (line_start == std::string::npos ? 0 : line_start + 1));
    auto comma = line.find(',');
    REQUIRE(comma != std::string::npos);
    double end = std::stod(line.substr(0, comma)) + std::stod(line.substr(comma + 1));
    CHECK(end == doctest::Approx(6.0).epsilon(0.02));
}

TEST_CASE("transcode: cancel stops it and removes the partial file") {
    auto src = make_source("tc-long.mkv", "-f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -c:v ffv1");
    auto j = simple_scene("libx264", {{"options", {{"preset", "veryslow"}}}}, "matroska");
    auto out = out_path("tc-cancelled.mkv");
    auto r = transcode(j, src, out, true);
    CHECK(r.r == RK_E_CANCELLED);
    CHECK(r.status.state == RK_TRANSCODE_CANCELLED);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(out.begin(), out.end()))));
}

TEST_CASE("transcode: cancelling while the network writer drains stops the stream and removes the file") {
    auto src = make_source("tc-paced.mkv", "-f lavfi -i testsrc2=size=160x90:rate=25 -t 8 -c:v ffv1");
    auto j = simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska");
    node(j, "ts", "muxer", {{"format", "mpegts"}});
    node(j, "udp", "output.network", {{"url", "udp://127.0.0.1:45999?pkt_size=1316"}});
    link(j, "venc", "ts", "in0");
    link(j, "ts", "udp");
    approve(j);
    auto out = out_path("tc-paced-out.mkv");
    // 200 packets fit in the writer queue. The decoder finishes before the
    // writer has sent the first second, leaving the job waiting for the rest.
    const auto start = std::chrono::steady_clock::now();
    auto r = transcode(j, src, out, true);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 4.0);
    CHECK(r.r == RK_E_CANCELLED);
    CHECK(r.status.state == RK_TRANSCODE_CANCELLED);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(out.begin(), out.end()))));
}

namespace {
// Statistics folders two-pass jobs leave in %TEMP% (they should leave none).
size_t two_pass_folders() {
    size_t n = 0;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(fs::temp_directory_path(), ec))
        if (e.path().filename().wstring().starts_with(L"reflekt-2pass-")) ++n;
    return n;
}
long long file_size_of(const std::string& p) { return (long long)fs::file_size(fs::path(std::u8string(p.begin(), p.end()))); }
}  // namespace

TEST_CASE("transcode: an NVENC scene on a PC without a graphics card runs x265, in two passes for a size limit") {
    // The swap happens before the job starts, so the two-pass choice sees x265 (fallback.h).
    FakeHardware none;
    auto src = make_source("tc-fallback-src.mkv", "-f lavfi -i testsrc2=size=320x180:rate=30 -t 2 -c:v ffv1");
    auto j = simple_scene("hevc_nvenc", {{"pixelFormat", "p010le"}, {"global", {{"targetSizeMB", 1}}}, {"options", {{"preset", "p1"}, {"rc", "vbr"}}}}, "mp4");
    auto out = out_path("tc-fallback.mp4");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.passes == 2);
    auto v = ffprobe(out)["streams"][0];
    CHECK(v["codec_name"] == "hevc");
    CHECK(v["pix_fmt"] == "yuv420p10le");
    CHECK(file_size_of(out) <= 1000000);
}

TEST_CASE("transcode: a size limit on x264/x265 runs two passes and lands just under it") {
    // Grain makes every frame hard to compress, so the encoder has to spend, and keep to, the budget.
    auto src = make_source("tc-2pass-src.mkv", "-f lavfi -i testsrc2=size=640x360:rate=30 -t 10 -vf noise=alls=40:allf=t+u -c:v ffv1");
    const size_t folders = two_pass_folders();
    for (std::string enc : {"libx264", "libx265"}) {
        CAPTURE(enc);
        auto j = simple_scene(enc, {{"global", {{"targetSizeMB", 2}}}, {"options", {{"preset", "ultrafast"}}}}, "mp4");
        auto out = out_path("tc-2pass-" + enc + ".mp4");
        auto r = transcode(j, src, out);
        REQUIRE_MESSAGE(r.r == RK_OK, r.error);
        CHECK(r.status.passes == 2);
        CHECK(r.status.pass == 2);
        CHECK(r.status.fraction == doctest::Approx(1.0));
        const long long size = file_size_of(out);
        MESSAGE(enc << ": " << size << " bytes for a 2000000-byte target (two passes)");
        CHECK(size <= 2000000);
        // A hard ceiling leaves room for the container (1.5 %), headers (32 KB) and the rate
        // buffer the ceiling allows above itself (1/20 of the length): about 92 % used.
        CHECK(size >= 1780000);
        CHECK(std::stoll(ffprobe(out)["streams"][0]["nb_read_frames"].get<std::string>()) == 300);
    }
    CHECK(two_pass_folders() == folders);  // the statistics went with the job

    // "twoPass": false keeps one pass, with the wider margin.
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 2}, {"twoPass", false}}}, {"options", {{"preset", "ultrafast"}}}}, "mp4");
    auto out = out_path("tc-1pass-libx264.mp4");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.passes == 1);
    MESSAGE("libx264: " << file_size_of(out) << " bytes for a 2000000-byte target (one pass)");
    CHECK(file_size_of(out) <= 2000000);
}

TEST_CASE("transcode: capped CRF under a size limit runs one pass; crf beside a constant QP becomes a bitrate encode") {
    auto src = make_source("tc-2pass-src.mkv", "-f lavfi -i testsrc2=size=640x360:rate=30 -t 10 -vf noise=alls=40:allf=t+u -c:v ffv1");
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 1}}}, {"options", {{"preset", "ultrafast"}, {"crf", "18"}}}}, "mp4");
    auto out = out_path("tc-capped-crf.mp4");
    auto r = transcode(j, src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.passes == 1);
    MESSAGE("capped crf: " << file_size_of(out) << " bytes for a 1000000-byte target");
    CHECK(file_size_of(out) <= 1000000);
    // qp would ignore any ceiling and crf would override the bitrate: both go.
    auto k = simple_scene("libx264", {{"global", {{"targetSizeMB", 1}}}, {"options", {{"preset", "ultrafast"}, {"crf", "18"}, {"qp", "10"}}}}, "mp4");
    auto out2 = out_path("tc-crf-qp.mp4");
    auto r2 = transcode(k, src, out2);
    REQUIRE_MESSAGE(r2.r == RK_OK, r2.error);
    CHECK(r2.status.passes == 2);
    MESSAGE("crf + qp: " << file_size_of(out2) << " bytes for a 1000000-byte target");
    CHECK(file_size_of(out2) <= 1000000);
    CHECK(file_size_of(out2) >= 800000);
}

TEST_CASE("transcode: a disconnected encoder cannot trigger a second pass") {
    auto src = make_source("tc-unused.mkv", "-f lavfi -i testsrc2=size=160x90:rate=25 -t 0.5 -c:v ffv1");
    auto j = simple_scene("ffv1", json::object(), "matroska");
    node(j, "unused", "encoder", {{"media", "video"}, {"encoder", "libx264"}, {"global", {{"targetSizeMB", 1}}}});
    auto r = transcode(j, src, out_path("tc-unused-out.mkv"));
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.passes == 1);
}

TEST_CASE("transcode: two-pass statistics use a local filename regardless of the encoder label or ID") {
    auto src = make_source("tc-stats.mkv", "-f lavfi -i testsrc2=size=160x90:rate=25 -t 1 -c:v ffv1");
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.25}}}}, "mp4");
    j["nodes"][1]["id"] = j["links"][0]["to"]["node"] = j["links"][1]["from"]["node"] = "video/main";
    auto r = transcode(j, src, out_path("tc-stats-out.mp4"));
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    CHECK(r.status.passes == 2);
    CHECK(r.status.frames_encoded == 25);
}

TEST_CASE("transcode: a file over budget after all retries is a failure and leaves no output") {
    auto src = make_source("tc-redo.mkv", "-f lavfi -i testsrc2=size=160x90:rate=25 -t 1 -c:v ffv1");
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 0.25}, {"twoPass", false}}}}, "matroska");
    // Force a repeatable overshoot even if every video packet fits its budget.
    j["nodes"][2]["data"]["options"] = {{"reserve_index_space", "300000"}};
    auto out = out_path("tc-redo-out.mkv");
#ifdef _WIN32
    const auto marker = out_path("tc-redo-postprocess.txt");
    const std::string cmd = "cmd.exe /c echo ran > \"" + marker + "\"";
    node(j, "pp", "postprocess", {{"command", cmd}, {"waitForExit", true}});
    REQUIRE(rk_store_set_command_trusted(ctx(), cmd.c_str(), "", 1) == RK_OK);
#endif
    auto r = transcode(j, src, out);
#ifdef _WIN32
    CHECK(rk_store_set_command_trusted(ctx(), cmd.c_str(), "", 0) == RK_OK);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(marker.begin(), marker.end()))));
#endif
    CHECK(r.r == RK_E_IO);
    CHECK(r.status.state == RK_TRANSCODE_FAILED);
    CHECK(r.error.find("size target") != std::string::npos);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(out.begin(), out.end()))));
}

TEST_CASE("transcode: cancelling the first of two passes leaves no file and no statistics") {
    auto src = make_source("tc-long.mkv", "-f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -c:v ffv1");
    const size_t folders = two_pass_folders();
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 5}}}, {"options", {{"preset", "veryslow"}}}}, "matroska");
    auto out = out_path("tc-2pass-cancelled.mkv");
    auto r = transcode(j, src, out, true);
    CHECK(r.r == RK_E_CANCELLED);
    CHECK(r.status.state == RK_TRANSCODE_CANCELLED);
    CHECK(r.status.pass == 1);
    CHECK_FALSE(fs::exists(fs::path(std::u8string(out.begin(), out.end()))));
    CHECK(two_pass_folders() == folders);
}

TEST_CASE("transcode: GPU decoding gives the same pictures as the processor") {
    // Without a GPU decoder (CI) the job falls back to the processor and still passes.
    struct Src {
        const char* name;
        const char* args;
        const char* pix;
    };
    for (const Src& s : {Src{"tc-gpu-h264.mp4", "-c:v libx264 -preset ultrafast -pix_fmt yuv420p", "yuv420p"},
                         Src{"tc-gpu-hevc10.mp4", "-c:v libx265 -preset ultrafast -pix_fmt yuv420p10le -x265-params log-level=error", "yuv420p10le"}}) {
        const std::string name = s.name;
        CAPTURE(name);
        auto src = make_source(name, std::string("-f lavfi -i testsrc2=size=640x360:rate=30 -t 2 ") + s.args);
        auto j = simple_scene("ffv1", {{"pixelFormat", s.pix}}, "matroska");
        auto cpu = out_path(name + "-cpu.mkv"), gpu = out_path(name + "-gpu.mkv");
        auto a = transcode(j, src, cpu);
        REQUIRE_MESSAGE(a.r == RK_OK, a.error);
        CHECK(a.status.gpu_decode == 0);
        auto b = transcode(j, src, gpu, false, RK_TRANSCODE_HW_DECODE);
        REQUIRE_MESSAGE(b.r == RK_OK, b.error);
        const std::string how = name + (b.status.gpu_decode ? ": decoded on the GPU" : ": no GPU decoder here; decoded on the processor");
        MESSAGE(how);
        CHECK(b.status.frames_encoded == 60);
        // "HEVC only": H.264 stays on the processor whatever the GPU.
        auto c = transcode(j, src, out_path(name + "-hevc-only.mkv"), false, RK_TRANSCODE_HW_DECODE_HEVC);
        REQUIRE_MESSAGE(c.r == RK_OK, c.error);
        if (name.find("h264") != std::string::npos) CHECK(c.status.gpu_decode == 0);
        else CHECK(c.status.gpu_decode == b.status.gpu_decode);
        // Lossless out: the decoded pictures themselves, identical either way and to ffmpeg's.
        const std::string want = content_md5(src, "0:v", std::string("-pix_fmt ") + s.pix);
        CHECK(content_md5(cpu, "0:v") == want);
        CHECK(content_md5(gpu, "0:v") == want);
    }
}

TEST_CASE("transcode: a few damaged packets are skipped, the rest is encoded") {
    // H.264 elementary stream with bytes zeroed in the middle: the demuxer still reads it,
    // the decoder reports damaged data for some packets.
    auto src = make_source("tc-damaged-src.h264", "-f lavfi -i testsrc2=size=320x180:rate=25 -t 8 -c:v libx264 -preset ultrafast -g 25 -bsf:v h264_mp4toannexb");
    auto path = fs::path(std::u8string(src.begin(), src.end()));
    auto size = fs::file_size(path);
    FILE* f = _wfopen(path.c_str(), L"r+b");
    REQUIRE(f);
    std::vector<char> zeros(400, 0);
    for (double at : {0.35, 0.6}) {
        fseek(f, (long)(size * at), SEEK_SET);
        fwrite(zeros.data(), 1, zeros.size(), f);
    }
    fclose(f);
    auto out = out_path("tc-damaged-out.mkv");
    auto r = transcode(simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska"), src, out);
    REQUIRE_MESSAGE(r.r == RK_OK, r.error);
    auto frames = std::stoll(ffprobe(out)["streams"][0]["nb_read_frames"].get<std::string>());
    CHECK(frames > 150);  // most of the 200 frames survive
}

TEST_CASE("probe: threads sharing a context each get their own answer and error") {
    // Reflekt Transcode probes every dropped file at once on a thread pool, through one context,
    // while its window reads scenes through the same context.
    auto good = make_source("probe-mt.mkv", "-f lavfi -i testsrc2=size=320x180:rate=30 -t 0.5 -c:v ffv1");
    auto bad = out_path("probe-mt-bogus.mkv");
    {
        FILE* f = _wfopen(fs::path(std::u8string(bad.begin(), bad.end())).c_str(), L"wb");
        REQUIRE(f);
        fputs("not a video", f);
        fclose(f);
    }
    std::atomic<bool> go{false};
    std::mutex mu;
    std::vector<std::string> problems;
    auto note = [&](std::string what) {
        std::lock_guard lk(mu);
        if (problems.size() < 5) problems.push_back(std::move(what));
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t)
        threads.emplace_back([&, t] {
            while (!go) std::this_thread::yield();
            for (int i = 0; i < 25; ++i) {
                if ((t + i) % 3 == 0) {
                    // Reading what the call returned, after other threads have made calls of their own.
                    const char* j = rk_media_probe_json(ctx(), good.c_str());
                    if (!j) {
                        note("a good file failed: " + std::string(rk_context_last_error(ctx())));
                        continue;
                    }
                    std::this_thread::yield();
                    auto p = json::parse(j, nullptr, false);
                    if (p.is_discarded() || !p.contains("video") || p["video"]["width"] != 320)
                        note(std::string("a good file's answer was someone else's: ") + std::string(j).substr(0, 80));
                } else if ((t + i) % 3 == 1) {
                    if (rk_media_probe_json(ctx(), bad.c_str())) {
                        note("a bogus file probed fine");
                        continue;
                    }
                    std::this_thread::yield();
                    const std::string err = rk_context_last_error(ctx());
                    if (err.find("probe-mt-bogus.mkv") == std::string::npos) note("the bogus file's error was someone else's: " + err);
                } else {
                    const char* l = rk_store_list_json(ctx());
                    std::this_thread::yield();
                    if (json::parse(l, nullptr, false).is_discarded()) note("the scene list didn't parse");
                }
            }
        });
    go = true;
    for (auto& th : threads) th.join();
    CHECK_MESSAGE(problems.empty(), (problems.empty() ? std::string() : problems.front()));
}

TEST_CASE("transcode: a file that isn't media fails with a readable reason") {
    auto bogus = out_path("tc-bogus.mkv");
    FILE* f = _wfopen(fs::path(std::u8string(bogus.begin(), bogus.end())).c_str(), L"wb");
    REQUIRE(f);
    fputs("not a video", f);
    fclose(f);
    CHECK(rk_media_probe_json(ctx(), bogus.c_str()) == nullptr);
    auto r = transcode(simple_scene("libx264", json::object(), "matroska"), bogus, out_path("tc-bogus-out.mkv"));
    CHECK(r.r != RK_OK);
    CHECK(r.status.state == RK_TRANSCODE_FAILED);
    CHECK(r.error.find("tc-bogus.mkv") != std::string::npos);
}
