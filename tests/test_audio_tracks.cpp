// Multi-track audio from Premiere's Multichannel master (plugin/src/audio_tracks.h): the
// split itself, and an export that hands the core the split tracks the way the plug-in does.
#include "audio_tracks.h"

#include "helpers.h"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

using namespace th;
namespace at = rfx::audio_tracks;

TEST_CASE("audio tracks: channels of a host track in the master") {
    CHECK(at::channels_of(0, 8) == 2);
    CHECK(at::channels_of(3, 8) == 2);
    CHECK(at::channels_of(4, 8) == 0);   // no channels 9-10
    CHECK(at::channels_of(2, 5) == 1);   // channel 5 alone: a mono track
    CHECK(at::channels_of(0, 1) == 1);
    CHECK(at::channels_of(0, 0) == 0);
    CHECK(at::channels_of(-1, 8) == 2);  // the mix is stereo
    CHECK(at::channels_of(-1, 1) == 1);  // ... or mono for a mono master
    CHECK(at::channels_of(16, 32) == 0); // 32 channels at most
    CHECK(at::channels_of(15, 32) == 2);
    CHECK(at::first_channel(0) == 0);
    CHECK(at::first_channel(3) == 6);
    CHECK(std::string(at::layout_of(1)) == "mono");
    CHECK(std::string(at::layout_of(2)) == "stereo");
}

TEST_CASE("audio tracks: a scene that wants only the mix keeps Premiere's own mix") {
    auto p = at::plan({-1}, 8);
    CHECK_FALSE(p.split);
    CHECK(p.inputs == std::vector<int>{-1});
    CHECK(at::describe(p) == "the sequence mix");
    CHECK_FALSE(at::plan({}, 2).split);
}

TEST_CASE("audio tracks: plan for a split master") {
    SUBCASE("every master channel, inputs in the scene's order, duplicates once") {
        auto p = at::plan({-1, 0, 1, 1, 2}, 8);
        CHECK(p.split);
        CHECK(p.master_channels == 8);
        CHECK(p.inputs == std::vector<int>{-1, 0, 1, 2});
        CHECK(p.missing.empty());
        CHECK(at::describe(p) == "8-channel master split into 4 tracks: mix (stereo), track 0 (channels 1-2), track 1 (channels 3-4), track 2 (channels 5-6)");
    }
    SUBCASE("tracks past the master's channels are missing") {
        auto p = at::plan({0, 3, 7}, 4);
        CHECK(p.inputs == std::vector<int>{0});
        CHECK(p.missing == std::vector<int>{3, 7});
        CHECK(at::describe(p) == "4-channel master split into 1 track: track 0 (channels 1-2); no master channels for tracks 3, 7");
    }
    SUBCASE("odd last channel") {
        auto p = at::plan({2}, 5);
        CHECK(p.inputs == std::vector<int>{2});
        CHECK(at::describe(p) == "5-channel master split into 1 track: track 2 (channel 5, mono)");
    }
    SUBCASE("unknown master size: as many channels as the highest track needs") {
        auto p = at::plan({0, 2}, 0);
        CHECK(p.master_channels == 6);
        CHECK(p.inputs == std::vector<int>{0, 2});
    }
    SUBCASE("never more than 32 channels") {
        auto p = at::plan({0, 20}, 0);
        CHECK(p.master_channels == 32);
        CHECK(p.missing == std::vector<int>{20});
        CHECK(at::plan({0}, 64).master_channels == 32);
    }
}

TEST_CASE("audio tracks: planes point into the master, the mix sums the pairs") {
    std::vector<std::vector<float>> m(5, std::vector<float>(4));
    std::vector<const float*> mp;
    for (int c = 0; c < 5; ++c) {
        for (int i = 0; i < 4; ++i) m[c][i] = (float)(c + 1) + 0.1f * (float)i;
        mp.push_back(m[c].data());
    }
    const float* planes[2] = {};
    CHECK(at::planes_of(1, mp.data(), 5, planes) == 2);
    CHECK(planes[0] == m[2].data());
    CHECK(planes[1] == m[3].data());
    CHECK(at::planes_of(2, mp.data(), 5, planes) == 1);
    CHECK(planes[0] == m[4].data());
    CHECK(at::planes_of(-1, mp.data(), 5, planes) == 0);

    std::vector<float> l(4, 9.0f), r(4, 9.0f);
    float* out[2] = {l.data(), r.data()};
    at::mix(mp.data(), 5, 4, out);
    for (int i = 0; i < 4; ++i) {
        const float x = 0.1f * (float)i;
        CHECK(l[i] == doctest::Approx((1 + x) + (3 + x) + (5 + x)));  // channels 1, 3 and the mono 5
        CHECK(r[i] == doctest::Approx((2 + x) + (4 + x) + (5 + x)));  // channels 2, 4 and the mono 5
    }
    std::vector<float> mono(4);
    float* mout[1] = {mono.data()};
    at::mix(mp.data(), 1, 4, mout);
    CHECK(mono[2] == doctest::Approx(m[0][2]));
}

namespace {

// Decodes audio stream `index` of `file` to 32-bit float samples, channels interleaved.
std::vector<float> decode_stream(const std::string& file, int index, const std::string& name) {
    const std::string raw = out_path(name);
    std::remove(raw.c_str());
    run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y -i \"" + file + "\" -map 0:a:" + std::to_string(index) + " -f f32le -c:a pcm_f32le \"" + raw + "\"");
    std::ifstream f(std::filesystem::path(std::u8string(raw.begin(), raw.end())), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<float> s(bytes.size() / sizeof(float));
    if (!s.empty()) std::memcpy(s.data(), bytes.data(), s.size() * sizeof(float));
    return s;
}

}  // namespace

TEST_CASE("audio tracks: a mix-only scene folds a Multichannel master into its mix") {
    // Premiere's stereo from a Multichannel master is channels 1-2 alone, so fold only there.
    CHECK(at::should_fold(true, 6, 2));
    CHECK(at::should_fold(true, 6, 1));
    CHECK_FALSE(at::should_fold(true, 6, 6));   // a 5.1 export is left to Premiere
    CHECK_FALSE(at::should_fold(true, 2, 2));   // nothing to fold
    CHECK_FALSE(at::should_fold(false, 6, 2));  // a 5.1 master: Premiere downmixes it itself

    auto p = at::fold(6, 2);
    CHECK(p.split);
    CHECK(p.master_channels == 6);
    CHECK(p.inputs == std::vector<int>{-1});
    CHECK(at::mix_channels_of(p) == 2);
    CHECK(at::describe(p) == "6-channel master folded into the stereo mix");
    auto m = at::fold(5, 1);
    CHECK(at::mix_channels_of(m) == 1);
    CHECK(at::describe(m) == "5-channel master folded into the mono mix");
    CHECK(at::fold(40, 2).master_channels == 32);

    // Channel c holds c + 1. Stereo: left 1+3+5, right 2+4+6. A muted track's pair arrives
    // silent and adds nothing.
    std::vector<std::vector<float>> ch(6, std::vector<float>(4));
    for (int c = 0; c < 6; ++c) std::fill(ch[c].begin(), ch[c].end(), float(c + 1));
    std::vector<const float*> planes;
    for (auto& v : ch) planes.push_back(v.data());
    std::vector<float> l(4), r(4);
    float* out[2] = {l.data(), r.data()};
    at::mix(planes.data(), 6, 4, out, 2);
    CHECK(l[3] == doctest::Approx(9.0));
    CHECK(r[3] == doctest::Approx(12.0));
    std::fill(ch[2].begin(), ch[2].end(), 0.0f);  // track 1 (channels 3-4) muted
    std::fill(ch[3].begin(), ch[3].end(), 0.0f);
    at::mix(planes.data(), 6, 4, out, 2);
    CHECK(l[0] == doctest::Approx(6.0));
    CHECK(r[0] == doctest::Approx(8.0));

    // Mono: (left + right) / 2; an odd last channel counts whole, as it sits on both sides.
    std::vector<float> mono(4);
    float* mout[1] = {mono.data()};
    at::mix(planes.data(), 6, 4, mout, 1);
    CHECK(mono[1] == doctest::Approx((6.0 + 8.0) / 2));
    at::mix(planes.data(), 5, 4, mout, 1);  // channels 1, 2, 0, 0, 5
    CHECK(mono[1] == doctest::Approx((1.0 + 2.0) / 2 + 5.0));
    // A mono master into a stereo mix: the same on both sides.
    at::mix(planes.data(), 1, 4, out, 2);
    CHECK(l[2] == doctest::Approx(1.0));
    CHECK(r[2] == doctest::Approx(1.0));
}

TEST_CASE("audio tracks: a 5-channel master exported as mix + 3 tracks, each stream with its own channels") {
    // Master channel c holds the constant 0.05 * (c + 1), so each stream's content shows
    // which master channels reached it. FLAC keeps it (to 16-bit precision).
    const int master = 5, rate = 48000;
    auto j = scene("multitrack-master");
    node(j, "mux", "muxer", {{"format", "matroska"}});
    node(j, "out", "output.file", json::object());
    link(j, "mux", "out");
    const json tracks[] = {"mix", json::array({0}), json::array({1}), json::array({2})};
    for (int k = 0; k < 4; ++k) {
        const std::string in = "a" + std::to_string(k), enc = "e" + std::to_string(k);
        node(j, in, "input.audio", {{"tracks", tracks[k]}});
        node(j, enc, "encoder", {{"encoder", "flac"}, {"media", "audio"}});
        link(j, in, enc);
        link(j, enc, "mux", "in" + std::to_string(k));
    }

    rk_scene* sc = nullptr;
    const std::string text = j.dump();
    REQUIRE(rk_scene_load_json(ctx(), text.c_str(), &sc) == RK_OK);
    json hints = json::parse(rk_scene_host_hints_json(sc));
    std::vector<int> wanted;
    for (auto& t : hints["audio"]["tracks"]) wanted.push_back(t.get<int>());
    CHECK(wanted == std::vector<int>{-1, 0, 1, 2});

    // What the plug-in does with Premiere's master (render.cpp): plan, describe, push.
    const at::Plan plan = at::plan(wanted, master);
    REQUIRE(plan.split);
    REQUIRE(plan.inputs.size() == 4);
    std::vector<rk_audio_info> ai;
    for (int t : plan.inputs) {
        const int ch = at::channels_of(t, plan.master_channels);
        ai.push_back({sizeof(rk_audio_info), rate, ch, at::layout_of(ch), 1, t});
    }
    const std::string out = out_path("multitrack-master.mkv");
    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = sc;
    d.host_output_path = out.c_str();
    d.audio = ai.data();
    d.audio_count = (uint32_t)ai.size();
    rk_export* ex = nullptr;
    rk_result r = rk_export_begin(ctx(), &d, &ex);
    REQUIRE_MESSAGE(r == RK_OK, (ex ? rk_export_last_error(ex) : rk_context_last_error(ctx())));

    const int blip = 1200, blips = 40;  // one second
    std::vector<std::vector<float>> m(master, std::vector<float>(blip));
    std::vector<const float*> mp;
    for (int c = 0; c < master; ++c) {
        std::fill(m[c].begin(), m[c].end(), 0.05f * (float)(c + 1));
        mp.push_back(m[c].data());
    }
    std::vector<std::vector<float>> mixbuf(2, std::vector<float>(blip));
    for (int b = 0; b < blips && r == RK_OK; ++b) {
        for (size_t i = 0; i < plan.inputs.size() && r == RK_OK; ++i) {
            const float* planes[2] = {};
            int count = at::planes_of(plan.inputs[i], mp.data(), master, planes);
            if (plan.inputs[i] < 0) {
                float* o[2] = {mixbuf[0].data(), mixbuf[1].data()};
                at::mix(mp.data(), master, blip, o);
                planes[0] = o[0];
                planes[1] = o[1];
                count = 2;
            }
            CHECK(count == ai[i].channels);
            r = rk_export_push_audio(ex, (uint32_t)i, planes, blip);
        }
    }
    CHECK(r == RK_OK);
    r = rk_export_finish(ex);
    CHECK_MESSAGE(r == RK_OK, rk_export_last_error(ex));
    rk_export_destroy(ex);
    rk_scene_destroy(sc);

    json p = ffprobe(out);
    REQUIRE(p["streams"].size() == 4);
    const int want_channels[] = {2, 2, 2, 1};
    for (int k = 0; k < 4; ++k) CHECK(p["streams"][k]["channels"] == want_channels[k]);

    // Expected per-channel levels: mix = (1+3+5, 2+4+5) * 0.05, track 0 = channels 1-2,
    // track 1 = 3-4, track 2 = 5 (mono).
    const std::vector<std::vector<float>> want = {{0.45f, 0.55f}, {0.05f, 0.10f}, {0.15f, 0.20f}, {0.25f}};
    for (int k = 0; k < 4; ++k) {
        CAPTURE(k);
        auto s = decode_stream(out, k, "multitrack-stream" + std::to_string(k) + ".f32");
        const size_t ch = want[k].size();
        REQUIRE(s.size() >= ch * (size_t)rate / 2);
        for (size_t i = 1000; i < 1010; ++i)
            for (size_t c = 0; c < ch; ++c) CHECK(s[i * ch + c] == doctest::Approx(want[k][c]).epsilon(0.002));
    }
}
