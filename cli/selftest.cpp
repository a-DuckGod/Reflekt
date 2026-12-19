#include "selftest.h"

#include "loudness.h"
#include "synth.h"
#include "zipwriter.h"

#include <reflekt/product_config.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace selftest {

namespace fs = std::filesystem;
using clk = std::chrono::steady_clock;

const char* status_name(Status s) { return s == Status::Pass ? "pass" : s == Status::Skipped ? "skipped" : "fail"; }

namespace {

// ---------------------------------------------------------------- small helpers

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string u8str(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::string fmt_num(double v, int decimals) {
    char buf[64];
    snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

#ifdef _WIN32
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::string env(const wchar_t* name) {
    const wchar_t* v = _wgetenv(name);
    return v ? narrow(v) : std::string();
}
#else
std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}
#endif

// ---------------------------------------------------------------- scenes

json scene(const std::string& name) {
    return json{{"schemaVersion", 1},
                {"id", "5e1f7e57-0000-4000-8000-000000000001"},
                {"name", name},
                {"revision", 1},
                {"nodes", json::array()},
                {"links", json::array()}};
}

void node(json& s, const std::string& id, const std::string& type, json data) {
    s["nodes"].push_back({{"id", id}, {"type", type}, {"label", id}, {"data", std::move(data)}});
}

void link(json& s, const std::string& from, const std::string& to, const std::string& to_pin = "in") {
    s["links"].push_back({{"from", {{"node", from}, {"pin", "out"}}}, {"to", {{"node", to}, {"pin", to_pin}}}});
}

// Video input -> encoder -> muxer -> file, and optionally audio input -> encoder -> the same muxer.
json simple_scene(const std::string& name, const std::string& venc, json vdata, const std::string& muxer,
                  const std::string& aenc = "", json adata = json::object()) {
    json s = scene(name);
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

// Puts a filter between `from` and whatever it fed.
void insert_filter(json& s, const std::string& from, const std::string& id, json data) {
    for (auto& l : s["links"])
        if (l["from"]["node"] == from) l["from"]["node"] = id;
    node(s, id, "filter", std::move(data));
    link(s, from, id);
}

int channels_of(const std::string& layout) {
    if (layout == "mono") return 1;
    if (layout == "stereo") return 2;
    if (layout.rfind("5.1", 0) == 0) return 6;
    if (layout.rfind("7.1", 0) == 0) return 8;
    return 0;
}

// ---------------------------------------------------------------- encoding

struct EncodeOut {
    bool ok = false;
    std::string error;
    std::string fallback;  // the stand-in encoder, when one replaced a graphics-card encoder
};

EncodeOut encode(rk_context* ctx, const Check& c, const std::string& out) {
    EncodeOut res;
    rk_scene* sc = nullptr;
    const std::string text = c.scene.dump();
    if (rk_scene_load_json(ctx, text.c_str(), &sc) != RK_OK) {
        res.error = std::string("the scene was refused: ") + rk_context_last_error(ctx);
        return res;
    }
    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = c.width;
    vi.height = c.height;
    vi.par_num = vi.par_den = 1;
    vi.fps_num = c.fps_num;
    vi.fps_den = c.fps_den;
    vi.timebase_num = c.fps_den;
    vi.timebase_den = c.fps_num;
    vi.field_order = RK_FIELD_PROGRESSIVE;
    vi.pixel_format = c.pix;
    vi.total_frames = c.frames;

    const int ch = channels_of(c.audio_layout);
    std::vector<rk_audio_info> ai;
    if (ch > 0) {
        const int n = c.audio_tracks > 0 ? c.audio_tracks : 1;
        for (int t = 0; t < n; ++t)
            ai.push_back({sizeof(rk_audio_info), 48000, ch, c.audio_layout.c_str(), 1, c.audio_tracks > 0 ? t : -1});
    }
    // A stand-in for a graphics-card encoder is an info finding; say which one ran.
    try {
        json f = json::parse(rk_scene_validate_json(sc, c.video ? &vi : nullptr, ai.empty() ? nullptr : ai.data()));
        for (auto& x : f)
            if (x.value("code", "") == "I_ENCODER_FALLBACK" && x.contains("replacement"))
                res.fallback += (res.fallback.empty() ? "" : ", ") + x["replacement"].get<std::string>();
    } catch (...) {
    }

    std::vector<rk_chapter> chapters;
    std::vector<std::string> titles(c.chapters);
    const int64_t dur_us = (int64_t)c.frames * 1000000 * c.fps_den / c.fps_num;
    for (int i = 0; i < c.chapters; ++i) {
        titles[i] = "Chapter " + std::to_string(i + 1);
        chapters.push_back({sizeof(rk_chapter), dur_us * i / c.chapters, dur_us * (i + 1) / c.chapters, titles[i].c_str()});
    }

    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = sc;
    d.host_output_path = out.c_str();
    d.video = c.video ? &vi : nullptr;
    d.audio = ai.data();
    d.audio_count = (uint32_t)ai.size();
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();

    rk_export* ex = nullptr;
    if (rk_export_begin(ctx, &d, &ex) != RK_OK) {
        res.error = ex ? rk_export_last_error(ex) : rk_context_last_error(ctx);
        rk_export_destroy(ex);
        rk_scene_destroy(sc);
        return res;
    }
    synth::VideoBuffer vb;
    rk_video_frame vf;
    std::vector<std::vector<float>> planes;
    std::vector<const float*> ptrs;
    int64_t sent = 0;
    rk_result r = RK_OK;
    for (int n = 0; n < c.frames && r == RK_OK; ++n) {
        if (c.video) {
            synth::make_video_frame(vi, n, vb, vf);
            r = rk_export_push_video(ex, &vf);
        }
        const int64_t target = (int64_t)(n + 1) * 48000 * c.fps_den / c.fps_num;
        while (r == RK_OK && ch && sent < target) {
            const int cnt = (int)std::min<int64_t>(1024, target - sent);
            synth::make_audio(ch, 48000, sent, cnt, planes);
            ptrs.clear();
            for (auto& p : planes) ptrs.push_back(p.data());
            for (uint32_t t = 0; t < ai.size() && r == RK_OK; ++t) r = rk_export_push_audio(ex, t, ptrs.data(), cnt);
            sent += cnt;
        }
    }
    const rk_result fr = rk_export_finish(ex);
    res.ok = r == RK_OK && fr == RK_OK;
    if (!res.ok) res.error = rk_export_last_error(ex);
    rk_export_destroy(ex);
    rk_scene_destroy(sc);
    return res;
}

// ---------------------------------------------------------------- checking the file

std::optional<json> probe(rk_context* ctx, const std::string& path, std::string& err) {
    const char* j = rk_media_probe_json(ctx, path.c_str());
    if (!j) {
        err = rk_context_last_error(ctx);
        return std::nullopt;
    }
    try {
        return json::parse(j);
    } catch (const std::exception& e) {
        err = e.what();
        return std::nullopt;
    }
}

struct Decoded {
    bool ok = false;
    long long frames = 0;
    std::string error;
};

// Decodes the whole file through Reflekt Transcode's engine into nothing: the file plays from
// start to end, and how many video frames it holds. `wav` set: the first audio stream is also
// written there as 32-bit float WAV, for the loudness measurement.
Decoded decode(rk_context* ctx, const std::string& path, const json& p, const fs::path& work, const fs::path* wav = nullptr) {
    Decoded res;
    json s = scene("decode check");
    const bool has_video = p.contains("video") && p["video"].is_object();
    const size_t audio_count = p.contains("audio") ? p["audio"].size() : 0;
    if (wav) {
        node(s, "ain", "input.audio", {{"tracks", "mix"}});
        node(s, "aenc", "encoder", {{"encoder", "pcm_f32le"}, {"media", "audio"}});
        node(s, "mux", "muxer", {{"format", "wav"}});
        node(s, "out", "output.file", json::object());
        link(s, "ain", "aenc");
        link(s, "aenc", "mux", "in0");
        link(s, "mux", "out");
    } else {
        node(s, "mux", "muxer", {{"format", "nut"}});
        node(s, "out", "output.file", json::object());
        link(s, "mux", "out");
        int pin = 0;
        if (has_video) {
            node(s, "vin", "input.video", json::object());
            node(s, "venc", "encoder", {{"encoder", "rawvideo"}, {"media", "video"}});
            link(s, "vin", "venc");
            link(s, "venc", "mux", "in" + std::to_string(pin++));
        }
        for (size_t i = 0; i < audio_count; ++i) {
            const std::string a = "ain" + std::to_string(i), e = "aenc" + std::to_string(i);
            node(s, a, "input.audio", {{"tracks", json::array({(int)i})}});
            node(s, e, "encoder", {{"encoder", "pcm_s16le"}, {"media", "audio"}});
            link(s, a, e);
            link(s, e, "mux", "in" + std::to_string(pin++));
        }
    }
    rk_scene* sc = nullptr;
    const std::string text = s.dump();
    if (rk_scene_load_json(ctx, text.c_str(), &sc) != RK_OK) {
        res.error = std::string("decode scene: ") + rk_context_last_error(ctx);
        return res;
    }
    const std::string out = wav ? u8str(*wav) : u8str(work / "decode-check.nut");
    rk_transcode_desc d{sizeof d};
    d.scene = sc;
    d.input_path = path.c_str();
    d.output_path = out.c_str();
    d.flags = wav ? 0 : RK_EXPORT_NULL_OUTPUT;
    rk_transcode* t = nullptr;
    if (rk_transcode_start(ctx, &d, &t) != RK_OK) {
        res.error = std::string("could not start decoding: ") + rk_context_last_error(ctx);
        rk_scene_destroy(sc);
        return res;
    }
    const rk_result r = rk_transcode_wait(t);
    rk_transcode_status st{sizeof st};
    rk_transcode_get_status(t, &st);
    res.ok = r == RK_OK;
    res.frames = st.frames_encoded;
    if (!res.ok) res.error = rk_transcode_last_error(t);
    rk_transcode_destroy(t);
    rk_scene_destroy(sc);
    return res;
}

// Runs Reflekt Transcode's engine on one file; empty = it worked.
std::string transcode(rk_context* ctx, const json& sc_json, const std::string& in, const std::string& out) {
    rk_scene* sc = nullptr;
    const std::string text = sc_json.dump();
    if (rk_scene_load_json(ctx, text.c_str(), &sc) != RK_OK) return std::string("the scene was refused: ") + rk_context_last_error(ctx);
    rk_transcode_desc d{sizeof d};
    d.scene = sc;
    d.input_path = in.c_str();
    d.output_path = out.c_str();
    rk_transcode* t = nullptr;
    std::string err;
    if (rk_transcode_start(ctx, &d, &t) != RK_OK) err = std::string("could not start: ") + rk_context_last_error(ctx);
    else if (rk_transcode_wait(t) != RK_OK) err = rk_transcode_last_error(t);
    if (err.empty() && !t) err = "could not start";
    rk_transcode_destroy(t);
    rk_scene_destroy(sc);
    return err;
}

// Compares the file with what the check expects; empty = all good.
std::vector<std::string> verify(rk_context* ctx, const Check& c, const std::string& out, const fs::path& work, json& m) {
    std::vector<std::string> bad;
    const fs::path p = u8path(out);
    std::error_code ec;
    if (!fs::exists(p, ec)) return {"no file was written"};
    const auto bytes = (long long)fs::file_size(p, ec);
    m["bytes"] = bytes;
    if (bytes <= 0) return {"the file is empty"};

    std::string err;
    auto pr = probe(ctx, out, err);
    if (!pr) return {"the file can't be read: " + err};
    const json& info = *pr;
    {
        const std::string fmt = info.value("format", "");
        m["container"] = fmt.substr(0, fmt.find(','));  // "mov,mp4,m4a,..." is the MP4 family
    }
    const double dur = info.value("durationSec", 0.0);
    m["durationSec"] = std::round(dur * 1000) / 1000;
    const Expect& e = c.expect;

    // video
    const bool has_video = info.contains("video") && info["video"].is_object();
    if (!e.video_codec.empty()) {
        if (!has_video) {
            bad.push_back("no video stream");
        } else {
            const json& v = info["video"];
            m["video"] = {{"codec", v.value("codec", "")}, {"width", v.value("width", 0)}, {"height", v.value("height", 0)},
                          {"fps", std::round(v.value("fps", 0.0) * 1000) / 1000}, {"pixelFormat", v.value("pixelFormat", "")}};
            if (v.value("codec", "") != e.video_codec) bad.push_back("video is " + v.value("codec", std::string("?")) + ", expected " + e.video_codec);
            if (e.width && v.value("width", 0) != e.width) bad.push_back("width " + std::to_string(v.value("width", 0)) + ", expected " + std::to_string(e.width));
            if (e.height && v.value("height", 0) != e.height) bad.push_back("height " + std::to_string(v.value("height", 0)) + ", expected " + std::to_string(e.height));
            if (e.fps > 0 && std::abs(v.value("fps", 0.0) - e.fps) > 0.01) bad.push_back("frame rate " + fmt_num(v.value("fps", 0.0), 3) + ", expected " + fmt_num(e.fps, 3));
            if (!e.pix_fmt.empty() && v.value("pixelFormat", "") != e.pix_fmt) bad.push_back("pixel format " + v.value("pixelFormat", std::string("?")) + ", expected " + e.pix_fmt);
        }
    }

    // audio
    const json audio = info.contains("audio") ? info["audio"] : json::array();
    m["audioStreams"] = audio.size();
    if (!audio.empty()) m["audio"] = {{"codec", audio[0].value("codec", "")}, {"channels", audio[0].value("channels", 0)}, {"sampleRate", audio[0].value("sampleRate", 0)}};
    if (e.audio_streams >= 0 && (int)audio.size() != e.audio_streams)
        bad.push_back(std::to_string(audio.size()) + " audio stream(s), expected " + std::to_string(e.audio_streams));
    if (!e.audio_codec.empty() && (audio.empty() || audio[0].value("codec", "") != e.audio_codec))
        bad.push_back("audio is " + (audio.empty() ? std::string("missing") : audio[0].value("codec", std::string("?"))) + ", expected " + e.audio_codec);
    if (e.audio_channels && (audio.empty() || audio[0].value("channels", 0) != e.audio_channels))
        bad.push_back("audio has " + std::to_string(audio.empty() ? 0 : audio[0].value("channels", 0)) + " channel(s), expected " + std::to_string(e.audio_channels));
    for (size_t i = 0; i < e.audio_languages.size(); ++i)
        if (i >= audio.size() || audio[i].value("language", "") != e.audio_languages[i])
            bad.push_back("audio stream " + std::to_string(i + 1) + " isn't tagged " + e.audio_languages[i]);

    // chapters
    const json chapters = info.contains("chapters") ? info["chapters"] : json::array();
    m["chapters"] = chapters.size();
    if (e.chapters >= 0 && (int)chapters.size() != e.chapters)
        bad.push_back(std::to_string(chapters.size()) + " chapter(s), expected " + std::to_string(e.chapters));
    for (size_t i = 0; i < e.chapter_titles.size() && i < chapters.size(); ++i)
        if (chapters[i].value("title", "") != e.chapter_titles[i]) bad.push_back("chapter " + std::to_string(i + 1) + " is called \"" + chapters[i].value("title", "") + "\"");

    // length
    const double want = e.duration > 0 ? e.duration : (double)c.frames * c.fps_den / c.fps_num;
    const double tolerance = 0.2 + 2.0 * c.fps_den / c.fps_num;
    if (std::abs(dur - want) > tolerance) bad.push_back("lasts " + fmt_num(dur, 2) + " s, expected " + fmt_num(want, 2) + " s");

    // size limit
    if (e.max_size_mb > 0) {
        m["targetBytes"] = (long long)(e.max_size_mb * 1e6);
        if (bytes > e.max_size_mb * 1e6) bad.push_back(fmt_num(bytes / 1e6, 3) + " MB, over the " + fmt_num(e.max_size_mb, 2) + " MB limit");
        if (e.min_size_mb > 0 && bytes < e.min_size_mb * 1e6)
            bad.push_back(fmt_num(bytes / 1e6, 3) + " MB: far under the " + fmt_num(e.max_size_mb, 2) + " MB limit (the budget went unused)");
    }

    // plays from start to end
    if (bad.empty()) {
        Decoded d = decode(ctx, out, info, work);
        if (!d.ok) {
            bad.push_back("doesn't decode to the end: " + d.error);
        } else if (has_video) {
            m["decodedFrames"] = d.frames;
            if (e.frames >= 0 && d.frames != e.frames)
                bad.push_back(std::to_string(d.frames) + " frames decoded, expected " + std::to_string(e.frames));
        }
    }

    // loudness
    if (bad.empty() && e.lufs) {
        const fs::path wav = work / "loudness-check.wav";
        Decoded d = decode(ctx, out, info, work, &wav);
        std::string werr;
        auto a = d.ok ? loudness::read_wav(wav, werr) : std::nullopt;
        if (!a) {
            bad.push_back("couldn't measure the loudness: " + (d.ok ? werr : d.error));
        } else {
            const double lufs = loudness::integrated_lufs(*a);
            m["lufs"] = std::round(lufs * 10) / 10;
            if (!(std::abs(lufs - *e.lufs) <= 1.5)) bad.push_back("loudness " + fmt_num(lufs, 1) + " LUFS, expected " + fmt_num(*e.lufs, 0) + " (within 1.5)");
        }
        fs::remove(wav, ec);
    }
    return bad;
}

// ---------------------------------------------------------------- the plan

struct Vendor {
    const char* suffix;
    const char* name;
};
const Vendor kVendors[] = {{"_nvenc", "NVIDIA (NVENC)"}, {"_amf", "AMD (AMF)"}, {"_qsv", "Intel (Quick Sync)"}};
const char* kFamilies[][2] = {{"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}};

std::string skip_reason_for(const json& encs, const std::string& name) {
    if (!encs.contains(name)) return "this FFmpeg build has no " + name;
    const json& e = encs[name];
    if (e.value("usable", false)) return "";
    const std::string why = e.value("reason", "");
    return why.empty() ? "not usable on this PC" : "not usable on this PC: " + why;
}

bool supports_pix(const json& encs, const std::string& name, const std::string& pix) {
    if (!encs.contains(name) || !encs[name].contains("pixelFormats")) return false;
    for (auto& p : encs[name]["pixelFormats"])
        if (p == pix) return true;
    return false;
}

// The first usable graphics-card encoder of a codec, NVIDIA first.
std::string first_gpu(const json& encs, const std::string& family) {
    for (const auto& v : kVendors) {
        const std::string n = family + v.suffix;
        if (skip_reason_for(encs, n).empty()) return n;
    }
    return "";
}

Check base(const std::string& id, const std::string& group, const std::string& name, const std::string& ext) {
    Check c;
    c.id = id;
    c.group = group;
    c.name = name;
    c.file = id + "." + ext;
    c.chapters = 0;
    return c;
}

void expect_video(Check& c, const std::string& codec) {
    c.expect.video_codec = codec;
    c.expect.width = c.width;
    c.expect.height = c.height;
    c.expect.fps = (double)c.fps_num / c.fps_den;
    c.expect.frames = c.frames;
}

// Graphics-card video with AAC in MP4: the stand-in is switched off, so a broken encoder fails
// instead of quietly running on another one.
json gpu_scene(const json& encs, const std::string& enc, bool ten_bit) {
    json v = {{"hardwareFallback", false}};
    const std::string pix = ten_bit && supports_pix(encs, enc, "p010le") ? "p010le" : supports_pix(encs, enc, "nv12") ? "nv12" : "";
    if (!pix.empty()) v["pixelFormat"] = pix;
    return simple_scene(enc + " test", enc, v, "mp4", "aac", {{"global", {{"bitrate", "192k"}}}});
}

json x264_scene(const std::string& name, const std::string& muxer = "mp4") {
    return simple_scene(name, "libx264", {{"options", {{"preset", "veryfast"}, {"crf", "23"}}}}, muxer, "aac", {{"global", {{"bitrate", "192k"}}}});
}

}  // namespace

// ---------------------------------------------------------------- public

json encoders(rk_context* ctx) {
    json out = json::object();
    try {
        json caps = json::parse(rk_context_capabilities_json(ctx, 0));
        for (auto& e : caps["encoders"]) {
            json x = {{"hardware", e.value("hardware", false)}, {"usable", e.value("usable", false)}, {"codec", e.value("codec", "")}};
            if (e.contains("reason")) x["reason"] = e["reason"];
            if (e.contains("pixelFormats")) x["pixelFormats"] = e["pixelFormats"];
            out[e.value("name", "")] = x;
        }
    } catch (...) {
    }
    return out;
}

std::vector<Check> plan(rk_context* ctx, const Options& o) {
    const json encs = encoders(ctx);
    std::vector<Check> checks;

    // ---- graphics-card encoders: each one this PC has, the others skipped ----
    const std::string g1 = "Graphics card encoders";
    for (const auto& fam : kFamilies)
        for (const auto& v : kVendors) {
            const std::string enc = std::string(fam[0]) + v.suffix;
            Check c = base("gpu-" + enc, g1, std::string(fam[1]) + " on " + v.name, "mp4");
            c.scene = gpu_scene(encs, enc, std::string(fam[0]) != "h264");
            expect_video(c, fam[0]);
            c.expect.audio_streams = 1;
            c.expect.audio_codec = "aac";
            c.skip_reason = skip_reason_for(encs, enc);
            checks.push_back(c);
        }

    // ---- software encoders ----
    const std::string g2 = "Processor encoders";
    struct Sw {
        const char *id, *enc, *codec, *name, *pix;
        json options;
    };
    const Sw sws[] = {
        {"cpu-x264", "libx264", "h264", "H.264 (x264)", "yuv420p", {{"preset", "veryfast"}, {"crf", "23"}}},
        {"cpu-x265", "libx265", "hevc", "HEVC 10-bit (x265)", "yuv420p10le", {{"preset", "veryfast"}, {"crf", "24"}}},
        {"cpu-svtav1", "libsvtav1", "av1", "AV1 10-bit (SVT-AV1)", "yuv420p10le", {{"preset", "10"}, {"crf", "35"}}},
    };
    for (const auto& s : sws) {
        Check c = base(s.id, g2, s.name, "mp4");
        c.scene = simple_scene(s.name, s.enc, {{"pixelFormat", s.pix}, {"options", s.options}}, "mp4", "aac", {{"global", {{"bitrate", "192k"}}}});
        expect_video(c, s.codec);
        c.expect.pix_fmt = s.pix;
        c.expect.audio_codec = "aac";
        c.skip_reason = skip_reason_for(encs, s.enc);
        checks.push_back(c);
    }

    // ---- master codecs ----
    const std::string g3 = "Master codecs";
    {
        Check c = base("master-prores", g3, "ProRes 422 HQ + PCM in MOV", "mov");
        c.frames = 60;
        c.scene = simple_scene(c.name, "prores_ks", {{"pixelFormat", "yuv422p10le"}, {"options", {{"profile", "3"}}}}, "mov", "pcm_s24le");
        expect_video(c, "prores");
        c.expect.audio_codec = "pcm_s24le";
        c.skip_reason = skip_reason_for(encs, "prores_ks");
        checks.push_back(c);
    }
    {
        Check c = base("master-dnxhr", g3, "DNxHR HQX + PCM in MOV", "mov");
        c.frames = 60;
        c.scene = simple_scene(c.name, "dnxhd", {{"pixelFormat", "yuv422p10le"}, {"options", {{"profile", "dnxhr_hqx"}}}}, "mov", "pcm_s24le");
        expect_video(c, "dnxhd");
        c.expect.audio_codec = "pcm_s24le";
        c.skip_reason = skip_reason_for(encs, "dnxhd");
        checks.push_back(c);
    }
    {
        Check c = base("master-ffv1", g3, "FFV1 lossless + FLAC in MKV", "mkv");
        c.frames = 60;
        c.scene = simple_scene(c.name, "ffv1", {{"options", {{"level", "3"}}}}, "matroska", "flac");
        expect_video(c, "ffv1");
        c.expect.audio_codec = "flac";
        c.skip_reason = skip_reason_for(encs, "ffv1");
        checks.push_back(c);
    }

    // ---- built-in presets, as Premiere would run them ----
    const std::string g4 = "Built-in presets";
    std::vector<fs::path> files;
    std::error_code ec;
    if (!o.library_dir.empty())
        for (auto& e : fs::directory_iterator(o.library_dir, ec))
            if (e.path().extension() == ".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        json s;
        try {
            s = json::parse(read_text(f));
        } catch (...) {
            Check c = base("preset-" + u8str(f.stem()), g4, u8str(f.filename()), "out");
            c.skip_reason = "the preset file can't be read";
            checks.push_back(c);
            continue;
        }
        Check c = base("preset-" + u8str(f.stem()), g4, s.value("name", u8str(f.stem())), "out");
        // Premiere's own sizes for the presets made for them; the others take a 1080p60 timeline.
        const std::string id = u8str(f.stem());
        if (id.find("shorts") != std::string::npos || id.find("vertical") != std::string::npos) c.width = 1080, c.height = 1920;
        else if (!o.quick && id.find("4k") != std::string::npos) c.width = 3840, c.height = 2160;
        else if (!o.quick && id.find("1440p") != std::string::npos) c.width = 2560, c.height = 1440;
        bool has_video_in = false, fps_filter = false, scaled = false;
        int scale_w = 0, scale_h = 0;
        std::string venc;
        for (auto& n : s["nodes"]) {
            const std::string type = n.value("type", "");
            json& d = n["data"];
            if (type == "input.video") has_video_in = true;
            if (type == "filter" && (d.value("filter", "") == "fps" || d.value("filter", "") == "framerate")) fps_filter = true;
            if (type == "filter" && d.value("filter", "") == "scale" && d.contains("options")) {
                if (o.quick) {  // the same preset, at 360p so slow PCs finish quickly
                    d["options"]["w"] = "-2";
                    d["options"]["h"] = "360";
                }
                auto num = [&](const char* k) {
                    if (!d["options"].contains(k)) return 0;
                    const json& v = d["options"][k];
                    const std::string t = v.is_string() ? v.get<std::string>() : v.dump();
                    int value = 0;
                    const auto end = t.data() + t.size();
                    auto parsed = std::from_chars(t.data(), end, value);
                    return parsed.ec == std::errc{} && parsed.ptr == end && (value == -2 || value > 0) ? value : 0;
                };
                scaled = true;
                scale_w = num("w");
                scale_h = num("h");
            }
            if (type == "encoder" && d.value("media", "") == "video" && venc.empty()) {
                venc = d.value("encoder", "");
                if (d.contains("global") && d["global"].contains("targetSizeMB") && d["global"]["targetSizeMB"].is_number())
                    c.expect.max_size_mb = d["global"]["targetSizeMB"].get<double>();
            }
            if (type == "encoder" && d.value("media", "") == "audio" && channels_of(d.value("channelLayout", "")) == 6) c.audio_layout = "5.1";
        }
        c.video = has_video_in;
        // Short clips: a second of picture, three seconds of sound for the audio presets (one of
        // them evens out loudness, which needs a little to work with).
        c.frames = !c.video ? 180 : o.quick ? 15 : 30;
        c.scene = s;
        c.chapters = 2;  // presets that keep chapters show them; others ignore markers
        if (c.video && !venc.empty()) {
            c.expect.video_codec = encs.contains(venc) ? encs[venc].value("codec", "") : "";
            c.expect.fps = fps_filter ? 0 : (double)c.fps_num / c.fps_den;
            c.expect.frames = fps_filter ? -1 : c.frames;
            if (!scaled) {
                c.expect.width = c.width;
                c.expect.height = c.height;
            } else if (scale_h > 0) {
                c.expect.height = scale_h;
                if (scale_w > 0) c.expect.width = scale_w;
                // -2 keeps the shape: the width that goes with the height, rounded to even
                else if (scale_w == -2 && id.find("shorts") == std::string::npos)
                    c.expect.width = 2 * (int)std::lround((double)c.width * scale_h / c.height / 2.0);
            }
        }
        // The file type comes from the preset; the core names it.
        rk_scene* sc = nullptr;
        const std::string text = s.dump();
        if (rk_scene_load_json(ctx, text.c_str(), &sc) == RK_OK) {
            c.file = c.id + "." + rk_scene_primary_extension(sc);
            rk_scene_destroy(sc);
        }
        checks.push_back(c);
    }

    // ---- features ----
    const std::string g5 = "Features";
    auto size_target = [&](const std::string& id, const std::string& name, const std::string& enc) {
        Check c = base(id, g5, name, "mp4");
        c.width = 1280;
        c.height = 720;
        c.fps_num = 30;
        c.fps_den = 1;
        c.frames = 150;  // 5 s
        json v = enc == "libx264" ? json{{"options", {{"preset", "veryfast"}}}} : json{{"hardwareFallback", false}};
        v["global"] = {{"targetSizeMB", 1.0}};
        c.scene = simple_scene(name, enc.empty() ? "libx264" : enc, v, "mp4", "aac", {{"global", {{"bitrate", "96k"}}}});
        // Grain makes every frame hard to compress, so the encoder has to spend the whole budget.
        insert_filter(c.scene, "vin", "grain", {{"filter", "noise"}, {"media", "video"}, {"options", {{"alls", "40"}, {"allf", "t+u"}}}});
        expect_video(c, "h264");
        c.expect.max_size_mb = 1.0;
        if (enc == "libx264") c.expect.min_size_mb = 0.5;
        return c;
    };
    checks.push_back(size_target("feature-size-cpu", "Fit in 1 MB (x264)", "libx264"));
    {
        const std::string gpu = first_gpu(encs, "h264");
        Check c = size_target("feature-size-gpu", "Fit in 1 MB (graphics card H.264)", gpu.empty() ? "h264_nvenc" : gpu);
        if (gpu.empty()) c.skip_reason = "no graphics card H.264 encoder on this PC";
        else c.name = "Fit in 1 MB (" + gpu + ")";
        checks.push_back(c);
    }
    {
        Check c = base("feature-loudness", g5, "Loudness normalization to -14 LUFS (YouTube)", "mp4");
        c.width = 640;
        c.height = 360;
        c.fps_num = 30;
        c.fps_den = 1;
        c.frames = 300;  // 10 s: loudnorm looks 3 s ahead
        c.scene = x264_scene(c.name);
        // As Quick mode's Loudness row makes it.
        insert_filter(c.scene, "ain", "loud", {{"filter", "loudnorm"}, {"media", "audio"}, {"options", {{"I", "-14"}, {"TP", "-1"}, {"LRA", "11"}}}});
        expect_video(c, "h264");
        c.expect.audio_codec = "aac";
        c.expect.lufs = -14.0;
        checks.push_back(c);
    }
    {
        Check c = base("feature-multitrack", g5, "Three audio tracks become three streams", "mkv");
        c.width = 640;
        c.height = 360;
        c.frames = 60;
        c.audio_tracks = 3;
        json s = scene(c.name);
        node(s, "vin", "input.video", json::object());
        node(s, "venc", "encoder", {{"encoder", "libx264"}, {"media", "video"}, {"options", {{"preset", "veryfast"}}}});
        node(s, "mux", "muxer", {{"format", "matroska"}});
        node(s, "out", "output.file", json::object());
        link(s, "vin", "venc");
        link(s, "venc", "mux", "in0");
        link(s, "mux", "out");
        const char* langs[] = {"eng", "tur", "deu"};
        for (int t = 0; t < 3; ++t) {
            const std::string in = "a" + std::to_string(t), enc = "e" + std::to_string(t);
            node(s, in, "input.audio", {{"tracks", json::array({t})}, {"language", langs[t]}});
            node(s, enc, "encoder", {{"encoder", "aac"}, {"media", "audio"}});
            link(s, in, enc);
            link(s, enc, "mux", "in" + std::to_string(t + 1));
            c.expect.audio_languages.push_back(langs[t]);
        }
        c.scene = s;
        expect_video(c, "h264");
        c.expect.audio_streams = 3;
        checks.push_back(c);
    }
    for (const auto& [id, muxer, ext] : {std::tuple{"feature-chapters-mp4", "mp4", "mp4"}, std::tuple{"feature-chapters-mkv", "matroska", "mkv"}}) {
        Check c = base(id, g5, std::string("Markers become chapters (") + (std::string(ext) == "mp4" ? "MP4" : "MKV") + ")", ext);
        c.width = 640;
        c.height = 360;
        c.frames = 180;
        c.chapters = 3;
        c.scene = x264_scene(c.name, muxer);
        expect_video(c, "h264");
        c.expect.chapters = 3;
        c.expect.chapter_titles = {"Chapter 1", "Chapter 2", "Chapter 3"};
        checks.push_back(c);
    }
    {
        Check c = base("feature-surround", g5, "5.1 surround sound (AAC)", "mp4");
        c.width = 640;
        c.height = 360;
        c.frames = 60;
        c.audio_layout = "5.1";
        c.scene = x264_scene(c.name);
        expect_video(c, "h264");
        c.expect.audio_codec = "aac";
        c.expect.audio_channels = 6;
        checks.push_back(c);
    }
    {
        Check c = base("feature-vertical", g5, "Vertical 1080x1920", "mp4");
        c.width = 1080;
        c.height = 1920;
        c.frames = 60;
        c.scene = x264_scene(c.name);
        expect_video(c, "h264");
        checks.push_back(c);
    }
    for (const auto& [id, name, num, den, frames] : {std::tuple{"feature-23976", "23.976 frames per second", 24000, 1001, 48},
                                                     std::tuple{"feature-2997", "29.97 frames per second", 30000, 1001, 60}}) {
        Check c = base(id, g5, name, "mp4");
        c.fps_num = num;
        c.fps_den = den;
        c.frames = frames;
        c.scene = x264_scene(name);
        expect_video(c, "h264");
        checks.push_back(c);
    }
    {
        // Reflekt Transcode: a batch of two files through one preset-like scene (scaled to 720p).
        Check c = base("feature-transcode-batch", g5, "Reflekt Transcode batch (2 files to 720p H.264)", "mp4");
        c.frames = 60;
        c.batch = 2;
        c.scene = x264_scene("batch source");
        c.transcode_scene = x264_scene("batch transcode");
        insert_filter(c.transcode_scene, "vin", "scale", {{"filter", "scale"}, {"media", "video"}, {"options", {{"w", "-2"}, {"h", "720"}}}});
        expect_video(c, "h264");
        c.expect.width = 1280;
        c.expect.height = 720;
        c.expect.audio_codec = "aac";
        checks.push_back(c);
    }
    {
        const std::string gpu = first_gpu(encs, "hevc");
        Check c = base("feature-4k-gpu", g5, "4K60 HEVC 10-bit on the graphics card", "mp4");
        c.width = 3840;
        c.height = 2160;
        c.frames = 60;
        c.scene = gpu_scene(encs, gpu.empty() ? "hevc_nvenc" : gpu, true);
        expect_video(c, "hevc");
        if (!gpu.empty()) c.name = "4K60 HEVC 10-bit (" + gpu + ")";
        if (o.quick) c.skip_reason = "left out of the quick run";
        else if (gpu.empty()) c.skip_reason = "no graphics card HEVC encoder on this PC (the 4K presets cover 4K on the processor)";
        checks.push_back(c);
    }

    // ---- frame sizes and file names ----
    const std::string g6 = "Sizes and file names";
    {
        Check c = base("size-odd", g6, "Odd size 1281x721", "mp4");
        c.width = 1281;
        c.height = 721;
        c.frames = 30;
        c.scene = x264_scene(c.name);
        c.expect.video_codec = "h264";  // padded or cropped to even is fine; a clear refusal too
        c.expect.readable_error_mentions = "1281x721";
        checks.push_back(c);
    }
    for (const auto& [id, name, w, h] : {std::tuple{"size-1366", "Laptop size 1366x768", 1366, 768}, std::tuple{"size-small", "Small size 426x240", 426, 240}}) {
        Check c = base(id, g6, name, "mp4");
        c.width = w;
        c.height = h;
        c.frames = 30;
        c.scene = x264_scene(name);
        expect_video(c, "h264");
        checks.push_back(c);
    }
    {
        const std::string gpu = first_gpu(encs, "h264");
        Check c = base("size-1366-gpu", g6, "Laptop size 1366x768 on the graphics card", "mp4");
        c.width = 1366;
        c.height = 768;
        c.frames = 30;
        c.scene = gpu_scene(encs, gpu.empty() ? "h264_nvenc" : gpu, false);
        expect_video(c, "h264");
        if (gpu.empty()) c.skip_reason = "no graphics card H.264 encoder on this PC";
        else c.name = "Laptop size 1366x768 (" + gpu + ")";
        checks.push_back(c);
    }
    {
        Check c = base("name-unicode", g6, "Folder and file name with Turkish and Japanese letters", "mp4");
        c.frames = 30;
        c.file = "Çıktı test/Çıktı ğüşö İı – 日本語.mp4";
        c.scene = x264_scene(c.name);
        expect_video(c, "h264");
        checks.push_back(c);
    }
    {
        Check c = base("name-symbols", g6, "File name with spaces and symbols", "mp4");
        c.frames = 30;
        c.file = "with spaces/it's [final] (v2) & 100% #1.mp4";
        c.scene = x264_scene(c.name);
        expect_video(c, "h264");
        checks.push_back(c);
    }
    return checks;
}

Result run_check(rk_context* ctx, const Check& c, const Options& o) {
    Result r;
    r.id = c.id;
    r.group = c.group;
    r.name = c.name;
    if (!c.skip_reason.empty()) {
        r.status = Status::Skipped;
        r.detail = c.skip_reason;
        return r;
    }
    const auto t0 = clk::now();
    const fs::path out_path = o.work_dir / u8path(c.file);
    std::error_code ec;
    fs::create_directories(out_path.parent_path(), ec);
    fs::remove(out_path, ec);
    const std::string out = u8str(out_path);
    if (c.batch > 0) {
        std::vector<std::string> bad, files;
        const std::string ext = u8str(out_path.extension());
        for (int i = 1; i <= c.batch && bad.empty(); ++i) {
            const fs::path src = o.work_dir / u8path(c.id + " source " + std::to_string(i) + ".mp4");
            const fs::path dst = o.work_dir / u8path(c.id + " " + std::to_string(i) + (ext.empty() ? ".mp4" : ext));
            fs::remove(dst, ec);
            files.push_back(u8str(src));
            files.push_back(u8str(dst));
            EncodeOut e = encode(ctx, c, u8str(src));
            if (!e.ok) {
                bad.push_back("making clip " + std::to_string(i) + " failed: " + e.error);
                break;
            }
            if (std::string err = transcode(ctx, c.transcode_scene, u8str(src), u8str(dst)); !err.empty()) {
                bad.push_back("transcoding clip " + std::to_string(i) + " failed: " + err);
                break;
            }
            json m;
            for (auto& b : verify(ctx, c, u8str(dst), o.work_dir, m)) bad.push_back("clip " + std::to_string(i) + ": " + b);
            if (i == 1) r.measured = m;
        }
        r.status = bad.empty() ? Status::Pass : Status::Fail;
        if (bad.empty()) {
            r.detail = std::to_string(c.batch) + " clips transcoded to " + r.measured.value("container", std::string("?"));
            if (r.measured.contains("video")) r.detail += ", " + r.measured["video"].value("codec", std::string("")) + " " +
                                                         std::to_string(r.measured["video"].value("width", 0)) + "x" +
                                                         std::to_string(r.measured["video"].value("height", 0));
        } else {
            for (auto& b : bad) r.detail += (r.detail.empty() ? "" : "; ") + b;
        }
        if (!o.keep)
            for (auto& f : files) fs::remove(u8path(f), ec);
        r.seconds = std::round(std::chrono::duration<double>(clk::now() - t0).count() * 100) / 100;
        return r;
    }
    try {
        EncodeOut e = encode(ctx, c, out);
        r.encoder = e.fallback;
        if (!e.ok) {
            const std::string& want = c.expect.readable_error_mentions;
            if (!want.empty() && e.error.find(want) != std::string::npos) {
                r.status = Status::Pass;
                r.detail = "refused with a clear reason: " + e.error;
            } else {
                r.status = Status::Fail;
                r.detail = "the export failed: " + (e.error.empty() ? std::string("no reason given") : e.error);
            }
        } else {
            std::vector<std::string> bad = verify(ctx, c, out, o.work_dir, r.measured);
            if (bad.empty()) {
                r.status = Status::Pass;
                std::string d;
                if (r.measured.contains("video")) {
                    const json& v = r.measured["video"];
                    d = v.value("codec", "") + " " + std::to_string(v.value("width", 0)) + "x" + std::to_string(v.value("height", 0)) + " " +
                        fmt_num(v.value("fps", 0.0), 3) + " fps";
                    if (r.measured.contains("decodedFrames")) d += ", " + std::to_string(r.measured["decodedFrames"].get<long long>()) + " frames";
                } else if (r.measured.contains("audio")) {
                    d = r.measured["audio"].value("codec", "") + " " + std::to_string(r.measured["audio"].value("channels", 0)) + " ch";
                }
                if (c.expect.audio_channels && r.measured.contains("audio"))
                    d += ", " + std::to_string(r.measured["audio"].value("channels", 0)) + "-channel audio";
                if (r.measured.contains("lufs")) d += ", " + fmt_num(r.measured["lufs"].get<double>(), 1) + " LUFS";
                if (r.measured.contains("targetBytes")) d += ", " + fmt_num(r.measured["bytes"].get<long long>() / 1e6, 3) + " MB";
                if (r.measured.value("chapters", 0) > 0) d += ", " + std::to_string(r.measured["chapters"].get<size_t>()) + " chapters";
                if (r.measured.value("audioStreams", 0) > 1) d += ", " + std::to_string(r.measured["audioStreams"].get<size_t>()) + " audio streams";
                if (!r.encoder.empty()) d += " (ran on " + r.encoder + ")";
                r.detail = d;
            } else {
                r.status = Status::Fail;
                std::string d;
                for (auto& b : bad) d += (d.empty() ? "" : "; ") + b;
                r.detail = d;
            }
        }
    } catch (const std::exception& ex) {
        r.status = Status::Fail;
        r.detail = std::string("the self-test hit an error: ") + ex.what();
    }
    r.seconds = std::round(std::chrono::duration<double>(clk::now() - t0).count() * 100) / 100;
    if (!o.keep) fs::remove(out_path, ec);  // a few hundred MB in all otherwise
    return r;
}

std::vector<Result> run_all(rk_context* ctx, const Options& o, std::vector<std::string>* not_run) {
    std::vector<Check> checks = plan(ctx, o);
    if (o.on_event) {
        json list = json::array();
        for (auto& c : checks) list.push_back({{"id", c.id}, {"group", c.group}, {"name", c.name}});
        o.on_event({{"event", "plan"}, {"checks", list}});
    }
    std::vector<Result> results;
    for (auto& c : checks) {
        if (o.cancel && o.cancel->load()) {
            if (not_run)
                for (size_t i = results.size(); i < checks.size(); ++i) not_run->push_back(checks[i].name);
            break;
        }
        if (o.on_event && c.skip_reason.empty()) o.on_event({{"event", "start"}, {"id", c.id}, {"name", c.name}});
        Result r = run_check(ctx, c, o);
        if (o.on_event)
            o.on_event({{"event", "result"}, {"id", r.id}, {"group", r.group}, {"name", r.name}, {"status", status_name(r.status)},
                        {"seconds", r.seconds}, {"detail", r.detail}});
        results.push_back(std::move(r));
    }
    return results;
}

// ---------------------------------------------------------------- the PC

namespace {
#ifdef _WIN32
std::string reg_string(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[512] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return narrow(buf);
}
DWORD reg_dword(HKEY root, const wchar_t* key, const wchar_t* value) {
    DWORD v = 0, size = sizeof v;
    RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size);
    return v;
}
std::string file_version(const fs::path& exe) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &handle);
    if (!size) return {};
    std::vector<char> buf(size);
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, buf.data())) return {};
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", (void**)&fi, &len) || !fi) return {};
    return std::to_string(HIWORD(fi->dwProductVersionMS)) + "." + std::to_string(LOWORD(fi->dwProductVersionMS)) + "." +
           std::to_string(HIWORD(fi->dwProductVersionLS)) + "." + std::to_string(LOWORD(fi->dwProductVersionLS));
}
#endif
}  // namespace

json system_info(rk_context* ctx) {
    json j;
    try {
        j = json::parse(rk_context_system_info_json(ctx));
    } catch (...) {
        j = json::object();
    }
    j["reflekt"] = REFLEKT_VERSION;
    j.erase("host");
#ifdef _WIN32
    // The Windows release by name, as Settings shows it ("23H2"), with the update build.
    const wchar_t* cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const std::string build = reg_string(HKEY_LOCAL_MACHINE, cv, L"CurrentBuild");
    const std::string release = reg_string(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion");
    const DWORD ubr = reg_dword(HKEY_LOCAL_MACHINE, cv, L"UBR");
    if (!build.empty()) {
        const bool win11 = std::atoi(build.c_str()) >= 22000;
        j["os"] = std::string(win11 ? "Windows 11" : "Windows 10") + (release.empty() ? "" : " " + release) + " (build " + build +
                  (ubr ? "." + std::to_string(ubr) : "") + ")";
        j["osEdition"] = reg_string(HKEY_LOCAL_MACHINE, cv, L"EditionID");
    }
    // Graphics drivers: the version Windows reports for each adapter's user-mode driver.
    IDXGIFactory1* fac = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) {
        IDXGIAdapter1* ad = nullptr;
        json drivers = json::array();
        for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d;
            ad->GetDesc1(&d);
            LARGE_INTEGER umd{};
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && SUCCEEDED(ad->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
                const unsigned a = HIWORD(umd.HighPart), b = LOWORD(umd.HighPart), c = HIWORD(umd.LowPart), e = LOWORD(umd.LowPart);
                json x = {{"name", narrow(d.Description)}, {"driver", std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c) + "." + std::to_string(e)}};
                if (d.VendorId == 0x10DE) {  // NVIDIA's own numbering: 32.0.15.6094 is 560.94
                    const unsigned v = (c % 10) * 10000 + e;
                    x["nvidiaDriver"] = std::to_string(v / 100) + "." + (v % 100 < 10 ? "0" : "") + std::to_string(v % 100);
                }
                drivers.push_back(x);
            }
            ad->Release();
        }
        fac->Release();
        j["gpuDrivers"] = drivers;
    }
    // Adobe apps in Program Files, and whether the exporter is where they load it from.
    json adobe = json::array();
    const std::string pf = env(L"ProgramW6432").empty() ? env(L"ProgramFiles") : env(L"ProgramW6432");
    const fs::path adobe_dir = u8path(pf) / "Adobe";
    std::error_code ec;
    struct App {
        const char *prefix, *exe;
    };
    const App apps[] = {{"Adobe Premiere Pro", "Adobe Premiere Pro.exe"}, {"Adobe Media Encoder", "Adobe Media Encoder.exe"},
                        {"Adobe After Effects", "Support Files/AfterFX.exe"}};
    for (auto& e : fs::directory_iterator(adobe_dir, ec)) {
        const std::string folder = u8str(e.path().filename());
        for (const auto& a : apps) {
            if (folder.rfind(a.prefix, 0) != 0) continue;
            // A Beta install names its program "Adobe Premiere Pro (Beta).exe". A folder with
            // no program in it is what an uninstall leaves behind: not an installed app.
            const fs::path exe = e.path() / u8path(a.exe);
            fs::path found;
            for (const fs::path& p : {exe, exe.parent_path() / (exe.stem().u8string() + u8" (Beta).exe")})
                if (fs::is_regular_file(p, ec)) {
                    found = p;
                    break;
                }
            if (found.empty()) continue;
            const std::string v = file_version(found);
            adobe.push_back({{"app", folder}, {"version", v.empty() ? "unknown" : v}});
        }
    }
    j["adobe"] = adobe;
    const fs::path media_core = adobe_dir / "Common" / "Plug-ins" / "7.0" / "MediaCore" / "Reflekt";
    j["exporterInstalled"] = fs::exists(media_core / "Reflekt.prm", ec);
    if (fs::exists(media_core / "Reflekt.aex", ec) || fs::exists(media_core / "ReflektAE.aex", ec))
        j["afterEffectsModuleInstalled"] = true;
#endif
    // Only what describes the PC: the FFmpeg folder is under the install folder, which can
    // hold the user's name, and the configuration line is long and the same for every build.
    if (j.contains("ffmpeg") && j["ffmpeg"].is_object()) {
        j["ffmpeg"].erase("dir");
        j["ffmpeg"].erase("configuration");
    }
    return j;
}

json report_json(rk_context* ctx, const std::vector<Result>& results, const json& system, double seconds, bool quick) {
    json r;
    r["reflekt"] = REFLEKT_VERSION;
    r["selfTestFormat"] = 1;
    std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char when[32];
    std::strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", &utc);
    r["finishedAt"] = when;
    r["mode"] = quick ? "quick" : "full";
    r["seconds"] = std::round(seconds);
    int pass = 0, fail = 0, skip = 0;
    for (auto& x : results) (x.status == Status::Pass ? pass : x.status == Status::Fail ? fail : skip)++;
    r["summary"] = {{"passed", pass}, {"failed", fail}, {"skipped", skip}, {"total", (int)results.size()}};
    r["system"] = system;
    json hw = json::array();
    const json encs = encoders(ctx);  // kept: items() only refers to it
    for (auto& [name, e] : encs.items())
        if (e.value("hardware", false)) {
            json x = {{"name", name}, {"usable", e.value("usable", false)}};
            if (e.contains("reason")) x["reason"] = e["reason"];
            hw.push_back(x);
        }
    r["hardwareEncoders"] = hw;
    json checks = json::array();
    for (auto& x : results) {
        json c = {{"id", x.id}, {"group", x.group}, {"name", x.name}, {"status", status_name(x.status)}, {"seconds", x.seconds}, {"detail", x.detail}};
        if (!x.encoder.empty()) c["ranOn"] = x.encoder;
        if (!x.measured.empty()) c["measured"] = x.measured;
        checks.push_back(c);
    }
    r["checks"] = checks;
    r["notTested"] = "Exporting from Premiere Pro, Media Encoder and After Effects themselves: follow the manual steps in the tester checklist.";
    return r;
}

void mark_stopped(json& report, const std::vector<std::string>& not_run) {
    report["stoppedEarly"] = true;
    report["notRun"] = not_run;
}

std::string summary_text(const json& r) {
    std::ostringstream s;
    const json& sum = r["summary"];
    const int secs = r.value("seconds", 0);
    const bool stopped = r.value("stoppedEarly", false);
    const json not_run = r.contains("notRun") ? r["notRun"] : json::array();
    s << "Reflekt self-test, version " << r.value("reflekt", "") << " (" << r.value("mode", "") << " run"
      << (stopped ? ", stopped before the end" : "") << "), " << r.value("finishedAt", "") << "\n\n";
    if (stopped) {
        const int ran = sum.value("total", 0);
        s << "Stopped after " << ran << " of " << ran + (int)not_run.size() << " checks: " << not_run.size()
          << (not_run.size() == 1 ? " check" : " checks") << " didn't run.\n";
        s << "Result so far: " << sum.value("passed", 0) << " passed, " << sum.value("failed", 0) << " failed, " << sum.value("skipped", 0)
          << " skipped, in " << secs / 60 << " min " << secs % 60 << " s\n\n";
    } else {
        s << "Result: " << sum.value("passed", 0) << " passed, " << sum.value("failed", 0) << " failed, " << sum.value("skipped", 0)
          << " skipped, of " << sum.value("total", 0) << " checks, in " << secs / 60 << " min " << secs % 60 << " s\n\n";
    }

    const json& sys = r["system"];
    s << "This PC\n";
    s << "  " << sys.value("os", "") << "\n";
    s << "  Processor: " << sys.value("cpu", "") << " (" << sys.value("logicalCores", 0) << " threads)\n";
    s << "  Memory: " << (int)std::round(sys.value("ramGB", 0.0)) << " GB\n";
    if (sys.contains("gpus"))
        for (auto& g : sys["gpus"]) {
            s << "  Graphics: " << g.value("name", "") << ", " << g.value("vramMB", 0) << " MB";
            if (sys.contains("gpuDrivers"))
                for (auto& d : sys["gpuDrivers"])
                    if (d.value("name", "") == g.value("name", "")) {
                        s << ", driver " << d.value("driver", "");
                        if (d.contains("nvidiaDriver")) s << " (" << d["nvidiaDriver"].get<std::string>() << ")";
                    }
            s << "\n";
        }
    if (sys.contains("adobe")) {
        if (sys["adobe"].empty()) s << "  Adobe apps: none found in Program Files\n";
        for (auto& a : sys["adobe"]) s << "  " << a.value("app", "") << ": " << a.value("version", "") << "\n";
    }
    if (sys.contains("exporterInstalled"))
        s << "  Reflekt exporter in Adobe's shared plug-ins folder: " << (sys["exporterInstalled"].get<bool>() ? "yes" : "no") << "\n";
    if (sys.contains("ffmpeg")) s << "  FFmpeg " << sys["ffmpeg"].value("version", "") << " (" << sys["ffmpeg"].value("license", "") << ")\n";
    s << "\n";

    // Windows' own Media Foundation encoders count as hardware in FFmpeg, but on a PC
    // without a graphics card they run on the processor, so they get a line of their own.
    s << "Graphics card encoders this PC can use\n";
    bool any = false;
    std::string mf;
    for (auto& h : r["hardwareEncoders"]) {
        if (!h.value("usable", false)) continue;
        const std::string n = h.value("name", "");
        if (n.ends_with("_mf")) {
            mf += (mf.empty() ? "" : ", ") + n;
            continue;
        }
        s << "  " << n << "\n";
        any = true;
    }
    if (!any) s << "  none usable\n";
    if (!mf.empty()) s << "  Windows Media Foundation encoders: " << mf << "\n";
    s << "\n";

    auto line = [&](const json& c) {
        const std::string st = c.value("status", "");
        s << "  " << (st == "pass" ? "PASS " : st == "fail" ? "FAIL " : "skip ") << c.value("name", "");
        if (st != "skipped") s << " (" << fmt_num(c.value("seconds", 0.0), 1) << " s)";
        if (!c.value("detail", "").empty()) s << ": " << c.value("detail", "");
        s << "\n";
    };
    if (sum.value("failed", 0) > 0) {
        s << "Failed\n";
        for (auto& c : r["checks"])
            if (c.value("status", "") == "fail") {
                s << "  [" << c.value("group", "") << "]";
                line(c);
            }
        s << "\n";
    }
    std::string group;
    for (auto& c : r["checks"]) {
        if (c.value("group", "") != group) {
            group = c.value("group", "");
            s << group << "\n";
        }
        line(c);
    }
    if (!not_run.empty()) {
        s << "\nDidn't run (the self-test was stopped)\n";
        for (auto& n : not_run) s << "  " << n.get<std::string>() << "\n";
    }
    s << "\nNot tested here: " << r.value("notTested", "") << "\n";
    return s.str();
}

std::vector<std::string> profile_dirs() {
    std::vector<std::string> dirs;
#ifdef _WIN32
    const wchar_t* p = _wgetenv(L"USERPROFILE");
    if (p && *p) {
        dirs.push_back(narrow(p));
        wchar_t shortp[MAX_PATH] = {};
        if (GetShortPathNameW(p, shortp, MAX_PATH) && std::wstring(shortp) != p) dirs.push_back(narrow(shortp));
    }
#else
    const std::string h = env("HOME");
    if (!h.empty() && h != "/") dirs.push_back(h);
#endif
    return dirs;
}

std::string redact(const std::string& text, const std::vector<std::string>& dirs) {
    auto lower = [](std::string s) {
        for (char& ch : s)
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        return s;
    };
    std::vector<std::string> forms;
    for (std::string d : dirs) {
        while (d.size() > 3 && (d.back() == '\\' || d.back() == '/')) d.pop_back();
        if (d.size() < 4) continue;  // never a bare drive or "/"
        std::string fwd = d, esc;
        std::replace(fwd.begin(), fwd.end(), '\\', '/');
        for (char ch : d) esc += ch == '\\' ? std::string("\\\\") : std::string(1, ch);
        for (const auto& f : {d, fwd, esc})
            if (std::find(forms.begin(), forms.end(), f) == forms.end()) forms.push_back(f);
    }
    // Longest first, so the JSON-escaped form goes before the plain one it contains.
    std::sort(forms.begin(), forms.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    std::string out = text;
    for (const auto& f : forms) {
        const std::string lf = lower(f);
        std::string lo = lower(out), res;
        size_t pos = 0;
        for (size_t at; (at = lo.find(lf, pos)) != std::string::npos; pos = at + f.size()) res += out.substr(pos, at - pos) + "%USERPROFILE%";
        res += out.substr(pos);
        out = std::move(res);
    }
    return out;
}

bool write_zip(const fs::path& zip_path, const json& report, const fs::path& logs_dir, std::string& err, size_t max_log_bytes) {
    const auto dirs = profile_dirs();
    zipw::Writer z;
    const std::string bom = "\xEF\xBB\xBF";  // so Notepad on older Windows 10 reads the text as UTF-8
    z.add("summary.txt", bom + redact(summary_text(report), dirs));
    z.add("report.json", redact(report.dump(2), dirs));
    z.add("system.json", redact(report["system"].dump(2), dirs));
    // The newest logs first, until the budget is spent.
    std::vector<std::pair<fs::file_time_type, fs::path>> logs;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(logs_dir, ec))
        if (e.is_regular_file(ec)) logs.push_back({e.last_write_time(ec), e.path()});
    std::sort(logs.begin(), logs.end(), [](auto& a, auto& b) { return a.first > b.first; });
    size_t used = 0, skipped = 0;
    for (auto& [when, p] : logs) {
        if (used >= max_log_bytes) {
            ++skipped;
            continue;
        }
        // Redact before truncating so a cut never splits a profile path and leaves the user name behind.
        std::string text = redact(read_text(p), dirs);
        const size_t remaining = max_log_bytes - used;
        if (text.size() > remaining) {
            const std::string marker = "[... the start of this log is left out ...]\n";
            const std::string prefix = remaining > marker.size() ? marker : "";
            size_t cut = text.size() - (remaining - prefix.size());
            while (cut < text.size() && ((unsigned char)text[cut] & 0xC0) == 0x80) ++cut;  // don't split UTF-8
            text = prefix + text.substr(cut);
        }
        used += text.size();
        z.add("logs/" + u8str(p.filename()), text);
    }
    if (skipped) z.add("logs/README.txt", std::to_string(skipped) + " older log file(s) were left out to keep this zip small.\n");
    return z.save(zip_path, err);
}

fs::path default_out_dir() {
#ifdef _WIN32
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p))) {
        fs::path d(p);
        CoTaskMemFree(p);
        std::error_code ec;
        if (fs::is_directory(d, ec)) return d;
    } else if (p) {
        CoTaskMemFree(p);
    }
    const wchar_t* home = _wgetenv(L"USERPROFILE");
    return home ? fs::path(home) : fs::current_path();
#else
    const std::string h = env("HOME");
    std::error_code ec;
    if (!h.empty() && fs::is_directory(u8path(h) / "Desktop", ec)) return u8path(h) / "Desktop";
    return h.empty() ? fs::current_path() : u8path(h);
#endif
}

std::string zip_name(const std::string& version) {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char when[32];
    std::strftime(when, sizeof when, "%Y-%m-%d %H%M", &tm);
    return "Reflekt self-test " + version + " " + when + ".zip";
}

}  // namespace selftest
