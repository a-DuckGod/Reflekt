// The tester self-test (reflekt-cli self-test, Studio's Self-test button): its zip, its
// loudness meter, what it leaves out of the report, and the checks themselves.
#include "helpers.h"
#include "loudness.h"
#include "selftest.h"
#include "zipwriter.h"
#include "context.h"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

namespace {

// Every graphics card encoder in this FFmpeg build marked as absent, so planning the self-test
// doesn't test-open them here. Some of FFmpeg's (Intel Quick Sync's) leave a small allocation
// behind when they can't start, which the Linux address sanitizer build reports as a leak.
class NoGraphicsCard {
public:
    NoGraphicsCard() {
        rk_context* c = th::ctx();
        std::lock_guard lk(c->mu);
        void* it = nullptr;
        while (const AVCodec* a = av_codec_iterate(&it)) {
            if (!av_codec_is_encoder(a)) continue;
            if (!((a->capabilities & AV_CODEC_CAP_HARDWARE) != 0 || rk::is_hw_encoder_name(a->name))) continue;
            if (c->hw_probe.count(a->name)) continue;
            rk_context::HwProbe p;
            p.reason = "no graphics card in this test";
            c->hw_probe[a->name] = p;
            added_.emplace_back(a->name);
        }
    }
    ~NoGraphicsCard() {
        rk_context* c = th::ctx();
        std::lock_guard lk(c->mu);
        for (const auto& n : added_) c->hw_probe.erase(n);
    }
    NoGraphicsCard(const NoGraphicsCard&) = delete;
    NoGraphicsCard& operator=(const NoGraphicsCard&) = delete;

private:
    th::FakeHardware fake_;  // H.264, HEVC and AV1 on NVIDIA, AMD and Intel
    std::vector<std::string> added_;
};

fs::path u8p(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

uint32_t le32(const std::string& b, size_t at) {
    return (uint8_t)b[at] | (uint8_t)b[at + 1] << 8 | (uint8_t)b[at + 2] << 16 | (uint32_t)(uint8_t)b[at + 3] << 24;
}
uint16_t le16(const std::string& b, size_t at) { return (uint16_t)((uint8_t)b[at] | (uint8_t)b[at + 1] << 8); }

// The entries of a stored zip, read back through its central directory.
std::map<std::string, std::string> unzip(const std::string& z) {
    std::map<std::string, std::string> out;
    REQUIRE(z.size() >= 22);
    const size_t eocd = z.size() - 22;
    REQUIRE(le32(z, eocd) == 0x06054b50u);
    const uint16_t count = le16(z, eocd + 10);
    size_t at = le32(z, eocd + 16);
    for (uint16_t i = 0; i < count; ++i) {
        REQUIRE(le32(z, at) == 0x02014b50u);
        const uint32_t crc = le32(z, at + 16), size = le32(z, at + 20);
        const uint16_t nlen = le16(z, at + 28), xlen = le16(z, at + 30), clen = le16(z, at + 32);
        const uint32_t local = le32(z, at + 42);
        const std::string name = z.substr(at + 46, nlen);
        CHECK((le16(z, at + 8) & 0x0800) != 0);  // names are UTF-8
        REQUIRE(le32(z, local) == 0x04034b50u);
        const size_t data = local + 30 + le16(z, local + 26) + le16(z, local + 28);
        const std::string body = z.substr(data, size);
        CHECK(zipw::crc32(body.data(), body.size()) == crc);
        out[name] = body;
        at += 46 + nlen + xlen + clen;
    }
    return out;
}

void write_wav(const fs::path& p, const std::vector<std::vector<float>>& ch, int rate) {
    const uint32_t frames = (uint32_t)ch[0].size(), nch = (uint32_t)ch.size(), bytes = frames * nch * 4;
    std::ofstream f(p, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(3);  // IEEE float
    u16((uint16_t)nch);
    u32((uint32_t)rate);
    u32((uint32_t)rate * nch * 4);
    u16((uint16_t)(nch * 4));
    u16(32);
    f.write("data", 4);
    u32(bytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint32_t c = 0; c < nch; ++c) f.write((const char*)&ch[c][i], 4);
}

selftest::Options options(bool quick = false) {
    selftest::Options o;
    o.work_dir = th::out_dir() / "selftest";
    o.library_dir = fs::path(REFLEKT_SOURCE_DIR) / "library";
    o.quick = quick;
    fs::create_directories(o.work_dir);
    return o;
}

const selftest::Check& find(const std::vector<selftest::Check>& plan, const std::string& id) {
    for (auto& c : plan)
        if (c.id == id) return c;
    FAIL("no check " << id);
    static selftest::Check none;
    return none;
}

}  // namespace

TEST_CASE("self-test zip: stored entries with UTF-8 names and correct checksums") {
    CHECK(zipw::crc32("123456789", 9) == 0xCBF43926u);
    zipw::Writer w;
    w.add("summary.txt", "hello");
    w.add("logs/Çıktı.log", std::string(100000, 'x'));
    w.add("empty.txt", "");
    const fs::path p = u8p(th::out_path("selftest zip Çıktı.zip"));
    std::string err;
    REQUIRE(w.save(p, err));
    auto entries = unzip(slurp(p));
    REQUIRE(entries.size() == 3);
    CHECK(entries["summary.txt"] == "hello");
    CHECK(entries["logs/Çıktı.log"].size() == 100000);
    CHECK(entries["empty.txt"].empty());
    CHECK_FALSE(fs::exists(p.string() + ".part"));
}

TEST_CASE("self-test loudness meter: a known sine reads its level") {
    // Both channels of a 997 Hz sine at -20 dBFS peak read -20 LUFS (BS.1770's calibration point).
    const int rate = 48000;
    std::vector<std::vector<float>> ch(2, std::vector<float>(rate * 5));
    for (size_t i = 0; i < ch[0].size(); ++i) ch[0][i] = ch[1][i] = 0.1f * (float)std::sin(2 * 3.14159265358979 * 997.0 * i / rate);
    const fs::path p = u8p(th::out_path("selftest-sine.wav"));
    write_wav(p, ch, rate);
    std::string err;
    auto a = loudness::read_wav(p, err);
    REQUIRE_MESSAGE(a, err);
    CHECK(a->sample_rate == rate);
    CHECK(loudness::integrated_lufs(*a) == doctest::Approx(-20.0).epsilon(0.01));
    // Silence is below the gate: no level at all.
    for (auto& c : a->channels) std::fill(c.begin(), c.end(), 0.0f);
    CHECK(std::isinf(loudness::integrated_lufs(*a)));
}

TEST_CASE("self-test report: the user's folder never appears") {
    const std::vector<std::string> dirs = {"C:\\Users\\Ada Örnek"};
    const std::string text = "log c:\\users\\ada Örnek\\Desktop\\a.mp4 and C:/Users/Ada Örnek/x and {\"p\":\"C:\\\\Users\\\\Ada Örnek\\\\y\"}";
    const std::string r = selftest::redact(text, dirs);
    CHECK(r.find("Ada") == std::string::npos);
    CHECK(r.find("ada Ö") == std::string::npos);  // Windows paths ignore case (ASCII letters here)
    CHECK(r.find("%USERPROFILE%\\Desktop\\a.mp4") != std::string::npos);
    CHECK(r.find("%USERPROFILE%/x") != std::string::npos);
    CHECK(r.find("%USERPROFILE%\\\\y") != std::string::npos);
    // A bare drive is never taken for a profile folder.
    CHECK(selftest::redact("C:\\x", {"C:\\"}) == "C:\\x");
}

TEST_CASE("self-test plan: graphics card encoders this PC lacks are skipped, not failed") {
    NoGraphicsCard none;  // no graphics card encoder can run
    auto plan = selftest::plan(th::ctx(), options());
    int presets = 0;
    for (auto& c : plan) {
        if (c.group == "Built-in presets") ++presets;
        if (c.id.rfind("gpu-", 0) == 0) CHECK_MESSAGE(!c.skip_reason.empty(), c.id);
    }
    CHECK(presets == (int)th::library_files().size());
    CHECK_FALSE(find(plan, "feature-size-gpu").skip_reason.empty());
    CHECK_FALSE(find(plan, "feature-4k-gpu").skip_reason.empty());
    CHECK(find(plan, "cpu-x264").skip_reason.empty());
    auto r = selftest::run_check(th::ctx(), find(plan, "gpu-h264_nvenc"), options());
    CHECK(r.status == selftest::Status::Skipped);
}

TEST_CASE("self-test: processor encoders, features, sizes and file names pass") {
    NoGraphicsCard none;
    auto o = options();
    auto plan = selftest::plan(th::ctx(), o);
    for (const char* id : {"cpu-x264", "cpu-x265", "master-prores", "master-ffv1", "feature-size-cpu", "feature-loudness",
                           "feature-multitrack", "feature-chapters-mp4", "feature-chapters-mkv", "feature-surround",
                           "feature-vertical", "feature-23976", "feature-2997", "feature-transcode-batch", "size-odd", "size-1366", "size-small",
                           "name-unicode", "name-symbols"}) {
        const auto& c = find(plan, id);
        if (!c.skip_reason.empty()) {
            MESSAGE(id << " skipped: " << c.skip_reason);
            continue;
        }
        auto r = selftest::run_check(th::ctx(), c, o);
        CHECK_MESSAGE(r.status == selftest::Status::Pass, id << ": " << r.detail);
    }
}

TEST_CASE("self-test: a broken file is caught") {
    NoGraphicsCard none;
    auto o = options();
    auto plan = selftest::plan(th::ctx(), o);
    selftest::Check c = find(plan, "cpu-x264");
    c.expect.width = 1280;  // the file is 1920 wide
    auto r = selftest::run_check(th::ctx(), c, o);
    CHECK(r.status == selftest::Status::Fail);
    CHECK(r.detail.find("width 1920, expected 1280") != std::string::npos);
    c = find(plan, "feature-chapters-mkv");
    c.expect.chapters = 4;
    r = selftest::run_check(th::ctx(), c, o);
    CHECK(r.status == selftest::Status::Fail);
    CHECK(r.detail.find("3 chapter(s), expected 4") != std::string::npos);
}

TEST_CASE("self-test: every built-in preset passes in the quick run") {
    NoGraphicsCard none;
    auto o = options(true);
    for (auto& c : selftest::plan(th::ctx(), o)) {
        if (c.group != "Built-in presets") continue;
        auto r = selftest::run_check(th::ctx(), c, o);
        CHECK_MESSAGE(r.status != selftest::Status::Fail, c.id << ": " << r.detail);
    }
}

TEST_CASE("self-test zip: summary, report, system info and redacted logs") {
    NoGraphicsCard none;
    auto o = options();
    auto plan = selftest::plan(th::ctx(), o);
    std::vector<selftest::Result> results = {selftest::run_check(th::ctx(), find(plan, "size-small"), o),
                                             selftest::run_check(th::ctx(), find(plan, "gpu-av1_qsv"), o)};
    const json sys = selftest::system_info(th::ctx());
    CHECK(sys.contains("reflekt"));
    CHECK_FALSE(sys["ffmpeg"].contains("dir"));
    const json report = selftest::report_json(th::ctx(), results, sys, 12.0, false);
    CHECK(report["summary"]["total"] == 2);
    const std::string summary = selftest::summary_text(report);
    CHECK(summary.find("Small size 426x240") != std::string::npos);
    CHECK(summary.find("Not tested here") != std::string::npos);

    const fs::path logs = th::out_dir() / "selftest-logs";
    fs::remove_all(logs);
    fs::create_directories(logs);
    const auto dirs = selftest::profile_dirs();
    const std::string home = dirs.empty() ? std::string("/home/nobody-here") : dirs[0];
    std::ofstream(logs / "Reflekt Self-test-1.log") << "export to " << home << "/Videos/clip.mp4\n";
    std::ofstream(logs / "Premiere Pro-2.log") << std::string(5000, 'a');
    const fs::path zip = u8p(th::out_path("Reflekt self-test test.zip"));
    std::string err;
    REQUIRE_MESSAGE(selftest::write_zip(zip, report, logs, err, 3000), err);
    auto entries = unzip(slurp(zip));
    CHECK(entries.count("summary.txt"));
    CHECK(entries.count("report.json"));
    CHECK(entries.count("system.json"));
    CHECK(json::parse(entries["report.json"])["checks"].size() == 2);
    CHECK(entries.count("logs/Reflekt Self-test-1.log") + entries.count("logs/Premiere Pro-2.log") >= 1);
    if (!dirs.empty())
        for (auto& [name, body] : entries) CHECK_MESSAGE(body.find(home) == std::string::npos, name);
    size_t log_bytes = 0;
    for (auto& [name, body] : entries)
        if (name.rfind("logs/", 0) == 0 && name != "logs/README.txt") log_bytes += body.size();
    CHECK(log_bytes <= 3000);
    CHECK(selftest::zip_name("0.3.3").rfind("Reflekt self-test 0.3.3 ", 0) == 0);
}

TEST_CASE("self-test: a stopped run says so, and names the checks that didn't run") {
    NoGraphicsCard none;
    auto o = options(true);
    std::atomic<bool> stop{false};
    o.cancel = &stop;
    size_t ran = 0, planned = 0;
    o.on_event = [&](const json& e) {
        if (e.value("event", "") == "plan") planned = e["checks"].size();
        if (e.value("event", "") == "result" && ++ran == 3) stop = true;  // as Stop and save after three checks
    };
    std::vector<std::string> not_run;
    auto results = selftest::run_all(th::ctx(), o, &not_run);
    REQUIRE(results.size() == 3);
    CHECK(not_run.size() == planned - 3);
    json report = selftest::report_json(th::ctx(), results, json{{"os", "test"}}, 5.0, true);
    selftest::mark_stopped(report, not_run);
    const std::string summary = selftest::summary_text(report);
    MESSAGE(summary);
    CHECK(summary.find("(quick run, stopped before the end)") != std::string::npos);
    CHECK(summary.find("Stopped after 3 of " + std::to_string(planned) + " checks: " + std::to_string(planned - 3) + " checks didn't run.") !=
          std::string::npos);
    CHECK(summary.find("Didn't run (the self-test was stopped)") != std::string::npos);
    CHECK(summary.find(not_run.back()) != std::string::npos);
    CHECK(json::parse(report.dump())["notRun"].size() == planned - 3);
}

TEST_CASE("self-test: --keep preserves encoded test files and missing zip folders are created") {
    NoGraphicsCard none;
    auto o = options();
    auto plan = selftest::plan(th::ctx(), o);
    const auto& c = find(plan, "size-small");
    const fs::path expected_file = o.work_dir / u8p(c.file);

    o.keep = true;
    auto kept = selftest::run_check(th::ctx(), c, o);
    REQUIRE_MESSAGE(kept.status == selftest::Status::Pass, kept.detail);
    CHECK(fs::exists(expected_file));

    o.keep = false;
    auto cleaned = selftest::run_check(th::ctx(), c, o);
    REQUIRE_MESSAGE(cleaned.status == selftest::Status::Pass, cleaned.detail);
    CHECK_FALSE(fs::exists(expected_file));

    // Writer::save creates missing parent folders.
    zipw::Writer w;
    w.add("a.txt", "ok");
    const fs::path nested = th::out_dir() / "selftest-nested" / "sub" / "out.zip";
    std::error_code ec;
    fs::remove_all(th::out_dir() / "selftest-nested", ec);
    std::string err;
    REQUIRE_MESSAGE(w.save(nested, err), err);
    CHECK(fs::exists(nested));
}

TEST_CASE("self-test zip: redacts profile path even when a log is truncated mid-path") {
    const auto dirs = selftest::profile_dirs();
    if (dirs.empty()) return;
    const std::string home = dirs[0];
    const fs::path logs = th::out_dir() / "selftest-redact-trunc";
    fs::remove_all(logs);
    fs::create_directories(logs);
    // The old truncation order would cut off just the first byte of the profile path.
    std::string line = std::string(95, 'x') + home + "\\Desktop\\secret.mp4\n" + std::string(60, 'y');
    std::ofstream(logs / "trunc.log", std::ios::binary) << line;
    const fs::path zip = u8p(th::out_path("selftest-redact-trunc.zip"));
    json report = {{"reflekt", "0.0.0"}, {"mode", "quick"}, {"finishedAt", "2026-01-01T00:00:00Z"},
                   {"seconds", 1}, {"summary", {{"passed", 0}, {"failed", 0}, {"skipped", 0}, {"total", 0}}},
                   {"system", json::object()}, {"hardwareEncoders", json::array()}, {"checks", json::array()}};
    std::string err;
    const size_t budget = line.size() - 96;
    REQUIRE_MESSAGE(selftest::write_zip(zip, report, logs, err, budget), err);
    auto entries = unzip(slurp(zip));
    REQUIRE(entries.count("logs/trunc.log"));
    CHECK(entries["logs/trunc.log"].size() <= budget);
    CHECK(entries["logs/trunc.log"].find(std::string(20, 'y')) != std::string::npos);
    CHECK(entries["logs/trunc.log"].find(home) == std::string::npos);
    // Also make sure the trailing user-name segment wasn't left unredacted after truncation.
    const size_t slash = home.find_last_of("\\/");
    if (slash != std::string::npos && home.size() - slash > 3) {
        const std::string user = home.substr(slash + 1);
        CHECK(entries["logs/trunc.log"].find(user + "\\Desktop") == std::string::npos);
    }
}

TEST_CASE("self-test loudness meter: rejects bad sample sizes and handles tiny rates or uneven channels") {
    loudness::Audio bad_rate;
    bad_rate.sample_rate = 5;  // step = 5 / 10 == 0 previously divided by zero
    bad_rate.channels = {std::vector<float>(100, 0.5f)};
    CHECK(std::isinf(loudness::integrated_lufs(bad_rate)));

    loudness::Audio uneven;
    uneven.sample_rate = 48000;
    uneven.channels = {std::vector<float>(48000, 0.1f), std::vector<float>(100, 0.1f)};
    CHECK(std::isinf(loudness::integrated_lufs(uneven)));

    // 20-bit PCM WAV must be rejected rather than misread as 16-bit.
    const fs::path p = u8p(th::out_path("selftest-20bit.wav"));
    {
        std::ofstream f(p, std::ios::binary);
        auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
        auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
        f.write("RIFF", 4); u32(44); f.write("WAVEfmt ", 8);
        u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(20);
        f.write("data", 4); u32(8); u32(0); u32(0);
    }
    std::string err;
    CHECK_FALSE(loudness::read_wav(p, err).has_value());
}

// The whole self-test as a tester runs it, printed; minutes long, so only on request:
// reflekt-tests -tc="self-test: full run*" --no-skip
TEST_CASE("self-test: full run (manual)" * doctest::skip()) {
    auto o = options();
    const auto t0 = std::chrono::steady_clock::now();
    auto results = selftest::run_all(th::ctx(), o);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const json report = selftest::report_json(th::ctx(), results, selftest::system_info(th::ctx()), secs, false);
    MESSAGE(selftest::summary_text(report));
    CHECK(report["summary"]["failed"] == 0);
}
