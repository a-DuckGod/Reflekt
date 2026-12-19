#include "helpers.h"

#include "context.h"
#include "export.h"
#include "store.h"
#include "synth.h"
#include "util.h"

#include <doctest/doctest.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <cstdio>
#include <fstream>

extern "C" {
#include <libavutil/md5.h>
#include <libavutil/mem.h>
}

namespace th {

namespace fs = std::filesystem;

namespace {
std::string u8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
}  // namespace

fs::path out_dir() {
    static fs::path dir = [] {
        fs::path d = fs::path(REFLEKT_TEST_OUT);
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::string out_path(const std::string& name) { return u8(out_dir() / name); }

rk_context* ctx() {
    static rk_context* c = [] {
        rk_context_desc d{};
        d.struct_size = sizeof d;
        d.abi_version = RK_ABI_VERSION;
        d.host_name = "reflekt-tests";
        auto store = u8(out_dir() / "store");
        static std::string store_s = store;
        d.store_dir = store_s.c_str();
        d.log_level = RK_LOG_WARN;
        rk_context* x = nullptr;
        rk_result r = rk_context_create(&d, &x);
        if (r != RK_OK) {
            fprintf(stderr, "FFmpeg could not be loaded: %s\n", x ? rk_context_last_error(x) : "?");
            std::abort();
        }
        return x;
    }();
    return c;
}

// ---------------------------------------------------------------- scenes

json scene(const std::string& name) {
    return json{{"schemaVersion", 1},
                {"id", "00000000-0000-4000-8000-000000000001"},
                {"name", name},
                {"revision", 1},
                {"nodes", json::array()},
                {"links", json::array()}};
}

json& node(json& s, const std::string& id, const std::string& type, json data) {
    s["nodes"].push_back({{"id", id}, {"type", type}, {"label", id}, {"data", std::move(data)}});
    return s["nodes"].back();
}

void link(json& s, const std::string& from, const std::string& to, const std::string& to_pin) {
    s["links"].push_back({{"from", {{"node", from}, {"pin", "out"}}}, {"to", {{"node", to}, {"pin", to_pin}}}});
}

json simple_scene(const std::string& venc, json vdata, const std::string& muxer, const std::string& aenc, json adata) {
    json s = scene(venc + "+" + aenc + " in " + muxer);
    node(s, "vin", "input.video", json::object());
    vdata["encoder"] = venc;
    vdata["media"] = "video";
    node(s, "venc", "encoder", vdata);
    node(s, "mux", "muxer", {{"format", muxer}});
    node(s, "out", "output.file", json::object());
    link(s, "vin", "venc");
    link(s, "venc", "mux", "in0");
    link(s, "mux", "out");
    if (!aenc.empty()) {
        node(s, "ain", "input.audio", {{"tracks", "mix"}});
        adata["encoder"] = aenc;
        adata["media"] = "audio";
        node(s, "aenc", "encoder", adata);
        link(s, "ain", "aenc");
        link(s, "aenc", "mux", "in1");
    }
    return s;
}

void approve(const json& sj) {
    for (auto& n : sj["nodes"]) {
        const json& d = n.contains("data") ? n["data"] : json::object();
        if (n["type"] == "output.network" && d.contains("url"))
            REQUIRE(rk_store_set_destination_trusted(ctx(), "network", d["url"].get<std::string>().c_str(), 1) == RK_OK);
        if (n["type"] == "output.file" && d.contains("filename"))
            REQUIRE(rk_store_set_destination_trusted(ctx(), "file", d["filename"].get<std::string>().c_str(), 1) == RK_OK);
        if (n["type"] == "muxer" && d.contains("attachments"))
            for (auto& a : d["attachments"])
                REQUIRE(rk_store_set_destination_trusted(ctx(), "attachment", a["path"].get<std::string>().c_str(), 1) == RK_OK);
    }
}

// ---------------------------------------------------------------- encode

EncodeResult encode(const json& sj, const std::string& out, const EncodeOpts& o) {
    EncodeResult res;
    rk_scene* sc = nullptr;
    std::string text = sj.dump();
    if (rk_scene_load_json(ctx(), text.c_str(), &sc) != RK_OK) {
        res.begin = RK_E_SCENE_INVALID;
        res.error = rk_context_last_error(ctx());
        return res;
    }
    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = o.width;
    vi.height = o.height;
    vi.par_num = vi.par_den = 1;
    vi.fps_num = o.fps_num;
    vi.fps_den = o.fps_den;
    vi.timebase_num = o.fps_den;
    vi.timebase_den = o.fps_num;
    vi.field_order = o.field;
    vi.pixel_format = o.pix;
    vi.color_range = o.color_range;
    vi.color_space = o.color_space;
    vi.color_primaries = o.color_primaries;
    vi.color_transfer = o.color_transfer;
    vi.total_frames = o.frames;

    int ch = o.audio_layout.empty() ? 0 : o.audio_layout == "mono" ? 1 : o.audio_layout == "stereo" ? 2 : 6;
    std::vector<rk_audio_info> ai;
    if (ch) {
        int n = o.audio_tracks > 0 ? o.audio_tracks : 1;
        for (int t = 0; t < n; ++t)
            ai.push_back({sizeof(rk_audio_info), o.sample_rate, ch, o.audio_layout.c_str(), 1, o.audio_tracks > 0 ? t : -1});
    }
    std::vector<rk_chapter> chapters;
    std::vector<std::string> titles(o.chapters);
    int64_t dur = (int64_t)o.frames * 1000000 * o.fps_den / o.fps_num;
    for (int i = 0; i < o.chapters; ++i) {
        titles[i] = "Ch" + std::to_string(i + 1);
        chapters.push_back({sizeof(rk_chapter), dur * i / o.chapters, dur * (i + 1) / o.chapters, titles[i].c_str()});
    }

    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = sc;
    d.host_output_path = out.c_str();
    d.video = &vi;
    d.audio = ai.data();
    d.audio_count = (uint32_t)ai.size();
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();
    d.flags = o.flags;

    rk_export* ex = nullptr;
    res.begin = rk_export_begin(ctx(), &d, &ex);
    if (res.begin != RK_OK) {
        res.error = ex ? rk_export_last_error(ex) : rk_context_last_error(ctx());
        rk_export_destroy(ex);
        rk_scene_destroy(sc);
        return res;
    }
    res.filtergraph = rk_export_filtergraph_description(ex);
    // begin waits for the workers to open their encoders. No frames are queued yet.
    for (const auto& chain : ex->chains) {
        if (!chain->video || !chain->enc) continue;
        res.video_threads = chain->enc->thread_count;
        break;
    }

    synth::VideoBuffer vb;
    rk_video_frame vf;
    std::vector<std::vector<float>> planes;
    std::vector<const float*> ptrs;
    int64_t sent = 0;
    for (int n = 0; n < o.frames && res.push == RK_OK; ++n) {
        if (n == o.cancel_after) {
            rk_export_cancel(ex);
            break;
        }
        synth::make_video_frame(vi, n, vb, vf);
        if (o.frame) o.frame(vi, n, vf);
        res.push = rk_export_push_video(ex, &vf);
        int64_t target = (int64_t)(n + 1) * o.sample_rate * o.fps_den / o.fps_num;
        while (res.push == RK_OK && ch && sent < target) {
            int cnt = (int)std::min<int64_t>(1024, target - sent);
            synth::make_audio(ch, o.sample_rate, sent, cnt, planes);
            ptrs.clear();
            for (auto& p : planes) ptrs.push_back(p.data());
            for (uint32_t t = 0; t < ai.size() && res.push == RK_OK; ++t) res.push = rk_export_push_audio(ex, t, ptrs.data(), cnt);
            sent += cnt;
        }
    }
    res.finish = rk_export_finish(ex);
    rk_progress p{sizeof p};
    rk_export_get_progress(ex, &p);
    res.frames = p.frames_encoded;
    if (res.finish != RK_OK) res.error = rk_export_last_error(ex);
    rk_export_destroy(ex);
    rk_scene_destroy(sc);
    return res;
}

// ---------------------------------------------------------------- inspection

std::string run(const std::string& cmdline) {
#ifdef _WIN32
    std::wstring w = rk::widen("\"" + cmdline + "\" 2>NUL");
    FILE* p = _wpopen(w.c_str(), L"rb");
#else
    FILE* p = popen((cmdline + " 2>/dev/null").c_str(), "r");
#endif
    if (!p) return {};
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
#ifdef _WIN32
    _pclose(p);
#else
    pclose(p);
#endif
    return out;
}

json ffprobe(const std::string& path) {
    std::string out = run("\"" REFLEKT_FFPROBE "\" -v error -count_frames -show_streams -show_format -show_chapters -of json \"" + path + "\"");
    try {
        return json::parse(out);
    } catch (...) {
        return json::object();
    }
}

std::vector<json> findings(const json& sj) {
    rk_scene* sc = nullptr;
    std::string text = sj.dump();
    REQUIRE(rk_scene_load_json(ctx(), text.c_str(), &sc) == RK_OK);
    json f = json::parse(rk_scene_validate_json(sc, nullptr, nullptr));
    rk_scene_destroy(sc);
    return std::vector<json>(f.begin(), f.end());
}

bool has_finding(const std::vector<json>& f, const std::string& code, const std::string& sev) {
    for (auto& x : f)
        if (x["code"] == code && (sev.empty() || x["severity"] == sev)) return true;
    return false;
}

std::string md5_file(const std::string& path) {
    std::ifstream in(fs::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    AVMD5* m = av_md5_alloc();
    av_md5_init(m);
    char buf[1 << 16];
    while (in) {
        in.read(buf, sizeof buf);
        av_md5_update(m, (const uint8_t*)buf, (size_t)in.gcount());
    }
    uint8_t d[16];
    av_md5_final(m, d);
    av_free(m);
    char hex[33];
    for (int i = 0; i < 16; ++i) sprintf(hex + 2 * i, "%02x", d[i]);
    return hex;
}

bool usable_encoder(const std::string& name) {
    rk_context* c = ctx();  // loads FFmpeg (delay-loaded) before the first av call
    if (!avcodec_find_encoder_by_name(name.c_str())) return false;
    if (!rk::is_hw_encoder_name(name)) return true;
    return rk::probe_hw_encoder(c, name).usable;
}

// ---------------------------------------------------------------- built-in presets

std::vector<std::string> library_files() {
    std::vector<std::string> out;
    for (auto& e : fs::directory_iterator(fs::path(REFLEKT_SOURCE_DIR) / "library"))
        if (e.path().extension() == ".json") out.push_back(u8(e.path().filename()));
    std::sort(out.begin(), out.end());
    return out;
}

json library_scene(const std::string& file) {
    auto txt = rk::read_text_file(fs::path(REFLEKT_SOURCE_DIR) / "library" / file);
    REQUIRE_MESSAGE(txt, file);
    return json::parse(*txt);
}

FakeHardware::FakeHardware(const std::vector<std::string>& usable) {
    rk_context* c = ctx();
    std::lock_guard lk(c->mu);
    for (const char* fam : {"h264", "hevc", "av1"})
        for (const char* vendor : {"_nvenc", "_amf", "_qsv"}) {
            const std::string name = std::string(fam) + vendor;
            auto it = c->hw_probe.find(name);
            saved_[name] = it == c->hw_probe.end() ? std::nullopt : std::optional(std::pair(it->second.usable, it->second.reason));
            rk_context::HwProbe p;
            p.usable = std::find(usable.begin(), usable.end(), name) != usable.end();
            if (!p.usable) p.reason = "no such graphics card in this test";
            c->hw_probe[name] = p;
        }
}

FakeHardware::~FakeHardware() {
    rk_context* c = ctx();
    std::lock_guard lk(c->mu);
    for (auto& [name, was] : saved_) {
        if (!was) {
            c->hw_probe.erase(name);
            continue;
        }
        c->hw_probe[name].usable = was->first;
        c->hw_probe[name].reason = was->second;
    }
}

}  // namespace th
