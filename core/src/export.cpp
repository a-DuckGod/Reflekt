#include "export.h"

#include "fallback.h"
#include "frames.h"
#include "postprocess.h"
#include "store.h"
#include "tokens.h"
#include "trust.h"
#include "vuya420.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#include <thread>
#endif

#include <climits>

#include <algorithm>
#include <filesystem>
#include <cmath>
#include <future>
#include <random>

extern "C" {
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/spherical.h>
#include <libavutil/stereo3d.h>
}

void rk_export::fail(const std::string& msg) {
    {
        std::lock_guard lk(err_mu);
        if (error.empty()) error = msg;
    }
    if (!failed.exchange(true)) ctx->log.log(RK_LOG_ERROR, "{}", msg);
    for (auto& c : chains) c->queue.close();
}

namespace rk {

namespace {

template <class T>
std::vector<T> supported(const AVCodec* c, AVCodecConfig cfg) {
    const void* p = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(nullptr, c, cfg, 0, &p, &n) < 0 || !p) return {};
    auto* arr = static_cast<const T*>(p);
    return std::vector<T>(arr, arr + n);
}

// ---- option string helpers ----
std::string escape_filter_value(const std::string& v) {
    if (v.find_first_of(":,;[]='\\ ") == std::string::npos) return v;
    std::string out = "'";
    for (char c : v) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

std::string filter_string(const Node& n) {
    std::string s = n.str("filter");
    std::string args;
    if (n.data.contains("options") && n.data["options"].is_object())
        for (auto& [k, v] : n.data["options"].items())
            if (v.is_string()) args += (args.empty() ? "" : ":") + k + "=" + escape_filter_value(v.get<std::string>());
    std::string raw = n.str("raw");
    if (!raw.empty()) args += (args.empty() ? "" : ":") + raw;
    return args.empty() ? s : s + "=" + args;
}

int physical_cores();

// Same filter string, but lets user/preset scale nodes use all physical cores when threads aren't pinned.
std::string parsed_filter_string(const Node& n) {
    std::string s = filter_string(n);
    if (n.str("filter") != "scale") return s;
    const int cores = physical_cores();
    if (cores <= 1) return s;
    const bool has_threads = n.data.contains("options") && n.data["options"].is_object() && n.data["options"].contains("threads");
    if (has_threads || n.str("raw").find("threads") != std::string::npos) return s;
    return std::format("{}{}threads={}", s, s.find('=') == std::string::npos ? '=' : ':', cores);
}

// Transcode decoding on the GPU through CUDA: an encoder that takes a CUDA device (NVENC)
// gets the decoder's, so it works in the decoder's CUDA context instead of creating a second
// one on the same GPU. ffmpeg.exe does the same (hw_device_setup_for_encode). Same bitstream;
// on an idle RTX 3080 Ti H.264 4K60 -> NVENC HEVC 1080p went 5.32 -> 5.29 s, and with another
// program loading the GPU two contexts looked far slower (~30 s against ffmpeg's ~6 s).
// Not when the scene picks the encoder's GPU itself ("gpu"), which a shared device would
// override. REFLEKT_NO_SHARED_CUDA=1 turns it off (A/B).
void share_decode_device(rk_export* ex, AVCodecContext* e, const Node& enc_node) {
    if (const char* off = getenv("REFLEKT_NO_SHARED_CUDA"); !ex->decode_device || (off && *off && *off != '0')) return;
    const auto type = reinterpret_cast<const AVHWDeviceContext*>(ex->decode_device->data)->type;
    if (type != AV_HWDEVICE_TYPE_CUDA) return;
    const json& o = enc_node.data.value("options", json::object());
    if (o.is_object() && o.contains("gpu")) return;
    for (int i = 0; const AVCodecHWConfig* cfg = avcodec_get_hw_config(e->codec, i); ++i)
        if (cfg->device_type == type && (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
            e->hw_device_ctx = av_buffer_ref(ex->decode_device);
            if (e->hw_device_ctx)
                ex->ctx->log.log(RK_LOG_INFO, "{}: {} shares the decoder's {} device", enc_node.label, e->codec->name, av_hwdevice_get_type_name(type));
            return;
        }
}

bool parse_pos_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    long long v = 0;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
        if (v > 65535) return false;
    }
    if (v <= 0) return false;
    out = (int)v;
    return true;
}

// True when a leading scale filter is a pure 1:1 no-op on square-pixel input (lets presets skip redundant scaling and keep fast_vuya).
bool is_noop_scale(const Node& n, const rk_stream_info& v) {
    if (n.str("filter") != "scale" || !n.str("raw").empty() || v.width <= 0 || v.height <= 0) return false;
    const int pn = v.par_num > 0 ? v.par_num : 1, pd = v.par_den > 0 ? v.par_den : 1;
    if (pn != pd) return false;
    std::string w_str, h_str;
    if (n.data.contains("options") && n.data["options"].is_object()) {
        for (auto& [k, val] : n.data["options"].items()) {
            if (!val.is_string()) return false;
            if (k == "w" || k == "width") w_str = val.get<std::string>();
            else if (k == "h" || k == "height") h_str = val.get<std::string>();
            else if (k != "flags" && k != "threads") return false;
        }
    }
    int tw = 0, th = 0;
    const bool hw = parse_pos_int(w_str, tw), hh = parse_pos_int(h_str, th);
    auto auto_dim = [](const std::string& s, int src) {
        return s.empty() || s == "-1" || (s == "-2" && src % 2 == 0);
    };
    if (hw && hh) return tw == v.width && th == v.height;
    if (hh && th == v.height) return w_str == "iw" || auto_dim(w_str, v.width);
    if (hw && tw == v.width) return h_str == "ih" || auto_dim(h_str, v.height);
    return w_str == "iw" && h_str == "ih";
}

// ---- colour ----
struct Color {
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
    AVColorSpace space = AVCOL_SPC_UNSPECIFIED;
    AVColorPrimaries prim = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic trc = AVCOL_TRC_UNSPECIFIED;
};

Color resolve_color(const Node& in, const rk_stream_info& host, bool target_rgb) {
    Color c;
    c.range = host.color_range ? (AVColorRange)host.color_range : AVCOL_RANGE_UNSPECIFIED;
    c.space = host.color_space ? (AVColorSpace)host.color_space : AVCOL_SPC_UNSPECIFIED;
    c.prim = host.color_primaries ? (AVColorPrimaries)host.color_primaries : AVCOL_PRI_UNSPECIFIED;
    c.trc = host.color_transfer ? (AVColorTransferCharacteristic)host.color_transfer : AVCOL_TRC_UNSPECIFIED;
    auto ov = [&](const char* key, auto parse, auto& field) {
        std::string v = in.str(key, "auto");
        if (v.empty() || v == "auto") return;
        int r = parse(v.c_str());
        if (r >= 0) field = (std::remove_reference_t<decltype(field)>)r;
    };
    ov("colorRange", av_color_range_from_name, c.range);
    ov("colorSpace", av_color_space_from_name, c.space);
    ov("colorPrimaries", av_color_primaries_from_name, c.prim);
    ov("colorTransfer", av_color_transfer_from_name, c.trc);
    // Sensible SDR defaults when neither host nor scene said anything.
    if (c.space == AVCOL_SPC_UNSPECIFIED) c.space = AVCOL_SPC_BT709;
    if (c.prim == AVCOL_PRI_UNSPECIFIED) c.prim = c.space == AVCOL_SPC_BT2020_NCL ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
    if (c.trc == AVCOL_TRC_UNSPECIFIED) c.trc = AVCOL_TRC_BT709;
    if (c.range == AVCOL_RANGE_UNSPECIFIED) c.range = target_rgb ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    if (target_rgb) c.space = AVCOL_SPC_RGB;
    return c;
}

const char* scale_matrix_name(AVColorSpace s) {
    switch (s) {
        case AVCOL_SPC_BT2020_NCL: case AVCOL_SPC_BT2020_CL: return "bt2020";
        case AVCOL_SPC_SMPTE170M: case AVCOL_SPC_BT470BG: return "bt601";
        case AVCOL_SPC_SMPTE240M: return "smpte240m";
        case AVCOL_SPC_FCC: return "fcc";
        default: return "bt709";
    }
}

bool is_rgb(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d && (d->flags & AV_PIX_FMT_FLAG_RGB);
}
int depth_of(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d ? d->comp[0].depth : 8;
}
bool fmt_has_alpha(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
}

AVPixelFormat choose_pix_fmt(const AVCodec* c, const std::string& wanted, AVPixelFormat src, int src_depth, bool keep_alpha) {
    if (!wanted.empty() && wanted != "auto") return av_get_pix_fmt(wanted.c_str());
    std::vector<AVPixelFormat> fmts;
    for (auto f : supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT)) {
        auto* d = av_pix_fmt_desc_get(f);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) fmts.push_back(f);
    }
    if (fmts.empty()) return src;
    auto has = [&](AVPixelFormat f) { return std::find(fmts.begin(), fmts.end(), f) != fmts.end(); };
    if (keep_alpha)
        for (auto f : fmts)
            if (fmt_has_alpha(f)) return f;
    if (src_depth > 8)
        for (auto f : {AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_P010LE, AV_PIX_FMT_YUV422P10LE})
            if (has(f)) return f;
    for (auto f : {AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12, AV_PIX_FMT_YUV422P})
        if (has(f)) return f;
    fmts.push_back(AV_PIX_FMT_NONE);
    int loss = 0;
    return avcodec_find_best_pix_fmt_of_list(fmts.data(), src, keep_alpha ? 1 : 0, &loss);
}

AVSampleFormat choose_sample_fmt(const AVCodec* c, const std::string& wanted) {
    if (!wanted.empty() && wanted != "auto") return av_get_sample_fmt(wanted.c_str());
    auto fmts = supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT);
    if (fmts.empty()) return AV_SAMPLE_FMT_FLTP;
    for (auto f : {AV_SAMPLE_FMT_FLTP, AV_SAMPLE_FMT_FLT, AV_SAMPLE_FMT_S32P, AV_SAMPLE_FMT_S32, AV_SAMPLE_FMT_S16P, AV_SAMPLE_FMT_S16})
        if (std::find(fmts.begin(), fmts.end(), f) != fmts.end()) return f;
    return fmts.front();
}

int choose_sample_rate(const AVCodec* c, const json& want, int host_rate) {
    int r = int_or(want, host_rate);
    auto rates = supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE);
    if (rates.empty() || std::find(rates.begin(), rates.end(), r) != rates.end()) return r;
    if (std::find(rates.begin(), rates.end(), 48000) != rates.end()) return 48000;
    return *std::min_element(rates.begin(), rates.end(), [&](int a, int b) { return std::abs(a - r) < std::abs(b - r); });
}

std::string choose_layout(const AVCodec* c, const std::string& want, const AVChannelLayout& host) {
    AVChannelLayout target{};
    if (!want.empty() && want != "auto") av_channel_layout_from_string(&target, want.c_str());
    else av_channel_layout_copy(&target, &host);
    auto layouts = supported<AVChannelLayout>(c, AV_CODEC_CONFIG_CHANNEL_LAYOUT);
    if (!layouts.empty()) {
        bool ok = std::any_of(layouts.begin(), layouts.end(), [&](auto& l) { return av_channel_layout_compare(&l, &target) == 0; });
        if (!ok) {
            const AVChannelLayout* pick = nullptr;
            for (auto& l : layouts) if (l.nb_channels == target.nb_channels) { pick = &l; break; }
            if (!pick) for (auto& l : layouts) if (l.nb_channels == 2) { pick = &l; break; }
            if (!pick) pick = &layouts.front();
            av_channel_layout_uninit(&target);
            av_channel_layout_copy(&target, pick);
        }
    }
    char buf[128] = {};
    av_channel_layout_describe(&target, buf, sizeof buf);
    av_channel_layout_uninit(&target);
    return buf;
}

AVRational q(double v, int den) { return av_make_q((int)std::lround(v * den), den); }

void add_video_side_data(AVCodecContext* enc, const Node& n) {
    if (!n.data.contains("sideData")) return;
    const json& sd = n.data["sideData"];
    if (sd.contains("masteringDisplay")) {
        const json& m = sd["masteringDisplay"];
        if (auto* e = av_frame_side_data_new(&enc->decoded_side_data, &enc->nb_decoded_side_data,
                                             AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata), 0)) {
            auto* md = reinterpret_cast<AVMasteringDisplayMetadata*>(e->data);
            memset(md, 0, sizeof *md);
            const char* keys[3] = {"r", "g", "b"};
            bool prim = true;
            for (int i = 0; i < 3; ++i) {
                if (!m.contains(keys[i])) { prim = false; continue; }
                md->display_primaries[i][0] = q(m[keys[i]][0].get<double>(), 50000);
                md->display_primaries[i][1] = q(m[keys[i]][1].get<double>(), 50000);
            }
            if (m.contains("whitePoint")) {
                md->white_point[0] = q(m["whitePoint"][0].get<double>(), 50000);
                md->white_point[1] = q(m["whitePoint"][1].get<double>(), 50000);
            } else {
                prim = false;
            }
            md->has_primaries = prim;
            if (m.contains("minLuminance") && m.contains("maxLuminance")) {
                md->min_luminance = q(m["minLuminance"].get<double>(), 10000);
                md->max_luminance = q(m["maxLuminance"].get<double>(), 10000);
                md->has_luminance = 1;
            }
        }
    }
    if (sd.contains("contentLight")) {
        if (auto* e = av_frame_side_data_new(&enc->decoded_side_data, &enc->nb_decoded_side_data,
                                             AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata), 0)) {
            auto* cl = reinterpret_cast<AVContentLightMetadata*>(e->data);
            cl->MaxCLL = (unsigned)std::clamp<long long>(whole_or(sd["contentLight"], "maxCLL", 0), 0, 65535);
            cl->MaxFALL = (unsigned)std::clamp<long long>(whole_or(sd["contentLight"], "maxFALL", 0), 0, 65535);
        }
    }
}

// Copies HDR side data from the encoder to the stream and adds stereo3d/spherical.
void add_stream_side_data(AVStream* st, const AVCodecContext* enc, const Node& n) {
    for (int i = 0; i < enc->nb_decoded_side_data; ++i) {
        const AVFrameSideData* fsd = enc->decoded_side_data[i];
        AVPacketSideDataType t = fsd->type == AV_FRAME_DATA_MASTERING_DISPLAY_METADATA ? AV_PKT_DATA_MASTERING_DISPLAY_METADATA
                               : fsd->type == AV_FRAME_DATA_CONTENT_LIGHT_LEVEL         ? AV_PKT_DATA_CONTENT_LIGHT_LEVEL
                                                                                        : AV_PKT_DATA_NB;
        if (t == AV_PKT_DATA_NB) continue;
        if (av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, t)) continue;
        if (auto* p = av_packet_side_data_new(&st->codecpar->coded_side_data, &st->codecpar->nb_coded_side_data, t, fsd->size, 0))
            memcpy(p->data, fsd->data, fsd->size);
    }
    if (!n.data.contains("sideData")) return;
    const json& sd = n.data["sideData"];
    std::string s3d = sd.value("stereo3d", "none");
    if (s3d != "none") {
        size_t size = 0;
        if (AVStereo3D* s = av_stereo3d_alloc_size(&size)) {
            s->type = s3d == "sbs" ? AV_STEREO3D_SIDEBYSIDE : s3d == "tb" ? AV_STEREO3D_TOPBOTTOM : AV_STEREO3D_FRAMESEQUENCE;
            if (auto* p = av_packet_side_data_new(&st->codecpar->coded_side_data, &st->codecpar->nb_coded_side_data, AV_PKT_DATA_STEREO3D, size, 0))
                memcpy(p->data, s, size);
            av_free(s);
        }
    }
    std::string sph = sd.value("spherical", "none");
    if (sph != "none") {
        size_t size = 0;
        if (AVSphericalMapping* s = av_spherical_alloc(&size)) {
            s->projection = sph == "cubemap" ? AV_SPHERICAL_CUBEMAP : AV_SPHERICAL_EQUIRECTANGULAR;
            if (auto* p = av_packet_side_data_new(&st->codecpar->coded_side_data, &st->codecpar->nb_coded_side_data, AV_PKT_DATA_SPHERICAL, size, 0))
                memcpy(p->data, s, size);
            av_free(s);
        }
    }
}

AVDictionary* dict_from(const json& obj) {
    AVDictionary* d = nullptr;
    if (obj.is_object())
        for (auto& [k, v] : obj.items())
            if (v.is_string()) av_dict_set(&d, k.c_str(), v.get<std::string>().c_str(), 0);
    return d;
}

std::string leftover(AVDictionary* d) {
    std::string s;
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_iterate(d, e))) s += (s.empty() ? "" : ", ") + std::string(e->key);
    return s;
}

// Physical cores (not SMT threads); 0 (swscale picks) if Windows can't say.
int physical_cores() {
#ifndef _WIN32
    return (int)std::thread::hardware_concurrency();  // logical; only the sanitizer builds run here
#else
    static const int n = [] {
        DWORD len = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
        std::vector<char> buf(len);
        auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data());
        if (!len || !GetLogicalProcessorInformationEx(RelationProcessorCore, info, &len)) return 0;
        int cores = 0;
        for (DWORD off = 0; off < len; ++cores)
            off += reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + off)->Size;
        return cores;
    }();
    return n;
#endif
}

// Threads for vuya_to_yuv420p: half the physical cores, at most 4, so Premiere keeps the
// rest for rendering. 1080p60 h264_nvenc on an i7-8700K (6 cores): 1 thread 279 fps at
// 5.8 ms of CPU per frame, 3 threads 407 fps at 7.7 ms, 4 threads 443 fps at 8.5 ms;
// swscale's path was 304 fps at 17.2 ms.
int vuya_threads() { return std::clamp(physical_cores() / 2, 1, 4); }

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// CPU time (user + kernel) the calling thread has used so far, in ms.
double thread_cpu_ms() {
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    auto ms = [](FILETIME f) { return (double)(((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e4; };
    return ms(k) + ms(u);
#else
    timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
}

// How many host frames a video chain may hold waiting for its filter graph: enough to
// keep the host and the encoder from waiting on each other, within a memory budget.
// A 1080p frame is 3-8 MB and gets all 8; a 4K float frame is 133 MB, and 8 of those
// were over a gigabyte for no gain in speed.
size_t video_queue_depth(AVPixelFormat fmt, int width, int height) {
    if (const char* fixed = getenv("REFLEKT_VIDEO_QUEUE")) return (size_t)std::clamp(atoi(fixed), 1, 64);  // A/B: 8 was the fixed depth
    constexpr int64_t kBudget = 256ll << 20;
    const int bytes = av_image_get_buffer_size(fmt, width, height, 1);
    if (bytes <= 0) return 8;
    return (size_t)std::clamp<int64_t>(kBudget / bytes, 2, 8);
}

// ---------------------------------------------------------------- per-chain setup

// True if this video chain actually consumes alpha (alpha keep + filter or alpha encoder format).
bool chain_wants_alpha(const Chain& ch, const rk_stream_info& v) {
    const std::string alpha = ch.input->str("alpha", "auto");
    const bool keep_alpha = alpha == "keep" || (alpha == "auto" && v.has_alpha && host_format_has_alpha(v.pixel_format));
    if (!keep_alpha) return false;
    if (!ch.filters.empty()) return true;
    const AVCodec* codec = avcodec_find_encoder_by_name(ch.encoder->str("encoder").c_str());
    if (!codec) return true;
    const AVPixelFormat dst = choose_pix_fmt(codec, ch.encoder->str("pixelFormat", "auto"),
                                             host_av_format(v.pixel_format, true), host_format_depth(v.pixel_format), true);
    return dst == AV_PIX_FMT_NONE || fmt_has_alpha(dst);
}

bool apply_target_size(rk_export* ex, ChainRt& c, const json& g);

bool build_chain(rk_export* ex, ChainRt& c) {
    const Node& enc_node = *c.chain->encoder;
    const Node& in_node = *c.chain->input;
    const AVCodec* codec = avcodec_find_encoder_by_name(enc_node.str("encoder").c_str());
    if (!codec) {
        ex->fail("Encoder '" + enc_node.str("encoder") + "' not available.");
        return false;
    }
    c.graph.reset(checked(avfilter_graph_alloc()));
    c.graph->nb_threads = 0;
    std::string tail;

    PhaseScope ps(RK_PHASE_PRE_OPEN);
    size_t filter_start = 0;
    if (c.video) {
        const rk_stream_info& v = ex->video;
        const bool native = ex->native_fmt != AV_PIX_FMT_NONE;  // decoded file frames (Transcode)
        if (!c.chain->filters.empty() && is_noop_scale(*c.chain->filters[0], v)) filter_start = 1;
        AVPixelFormat src_fmt = native ? ex->native_fmt : host_av_format(v.pixel_format, ex->import_alpha);
        std::string alpha = in_node.str("alpha", "auto");
        bool src_alpha = native ? fmt_has_alpha(src_fmt) : host_format_has_alpha(v.pixel_format);
        bool keep_alpha = alpha == "keep" || (alpha == "auto" && v.has_alpha && src_alpha);
        AVPixelFormat dst = AV_PIX_FMT_NONE;
        std::string wanted = enc_node.str("pixelFormat", "auto");
        if (native && (wanted.empty() || wanted == "auto") && (keep_alpha || !fmt_has_alpha(src_fmt)))
            for (auto f : supported<AVPixelFormat>(codec, AV_CODEC_CONFIG_PIX_FORMAT))
                if (f == src_fmt) dst = src_fmt;  // a decoded file keeps its own format when the encoder takes it
        if (dst == AV_PIX_FMT_NONE)
            dst = choose_pix_fmt(codec, wanted, src_fmt, native ? depth_of(src_fmt) : host_format_depth(v.pixel_format), keep_alpha);
        if (dst == AV_PIX_FMT_NONE) {
            ex->fail(enc_node.label + ": cannot choose a pixel format.");
            return false;
        }
        Color col = resolve_color(in_node, v, is_rgb(dst));
        // Premiere's VUYA 8-bit frames straight into a yuv420p encoder (the usual SDR export):
        // the filter thread converts them with vuya_to_yuv420p instead of swscale's generic
        // path, ~2.5 instead of ~9 ms of CPU per 1080p frame, same result within 1 code value.
        // Only when nothing else touches the frame first and no matrix or range change is due.
        // REFLEKT_NO_FAST_VUYA=1 turns it off (A/B, or if it ever misbehaves).
        const AVColorRange host_range = v.color_range ? (AVColorRange)v.color_range : AVCOL_RANGE_MPEG;
        c.fast_vuya = !native && v.pixel_format == RK_PIX_VUYA8 && dst == AV_PIX_FMT_YUV420P && filter_start == c.chain->filters.size() &&
                      v.field_order == RK_FIELD_PROGRESSIVE && v.width % 2 == 0 && v.height % 2 == 0 &&
                      v.width >= kVuya420MinSize && v.height >= kVuya420MinSize && host_range == AVCOL_RANGE_MPEG &&
                      col.range == AVCOL_RANGE_MPEG && !getenv("REFLEKT_NO_FAST_VUYA");
        if (c.fast_vuya) src_fmt = AV_PIX_FMT_YUV420P;  // the graph's scale step is then a pass-through

        c.src = checked(avfilter_graph_alloc_filter(c.graph.get(), avfilter_get_by_name("buffer"), "in"));
        AVBufferSrcParameters* par = checked(av_buffersrc_parameters_alloc());
        par->format = src_fmt;
        par->width = v.width;
        par->height = v.height;
        par->time_base = {v.timebase_num, v.timebase_den};
        par->frame_rate = {v.fps_num, v.fps_den};
        par->sample_aspect_ratio = {v.par_num > 0 ? v.par_num : 1, v.par_den > 0 ? v.par_den : 1};
        c.src_space = is_rgb(src_fmt) ? AVCOL_SPC_RGB : col.space;
        c.src_range = is_rgb(src_fmt) ? AVCOL_RANGE_JPEG : (v.color_range ? (AVColorRange)v.color_range : AVCOL_RANGE_MPEG);
        par->color_space = c.src_space;
        par->color_range = c.src_range;
        av_buffersrc_parameters_set(c.src, par);
        av_free(par);
        if (avfilter_init_str(c.src, nullptr) < 0) {
            ex->fail("Cannot create video source filter.");
            return false;
        }
        // Explicit, never implicit: matrix + range conversion, then the encoder's format.
        // swscale slice-threads the conversion over one thread per physical core (its
        // default is 1 thread). One per logical core (threads=0) was slower: with the
        // host's push thread and the encoder busy too, 12 slices on 6 cores (i7-8700K)
        // made 1080p60 VUYA -> h264_nvenc 370 fps instead of 400.
        const std::string sws = std::format("scale=threads={}", physical_cores());
        const std::string out_matrix = scale_matrix_name(col.space);
        const std::string out_range = col.range == AVCOL_RANGE_JPEG ? "pc" : "tv";
        // Deep RGB (16-bit or float, the HDR path) to YUV: FFmpeg 8.1's legacy swscale scales
        // the result ~0.35% too high (white 943 instead of 940 at 10-bit, primaries off by
        // 2-3 codes). Its newer conversion code ("unstable" flag) is exact when it goes to
        // 4:4:4 16-bit, so convert there first, then subsample and drop to the encoder's depth
        // (YUV to YUV, same matrix and range). Measured on a 4-core runner: 16-bit RGB about
        // 25-30% faster than one step, float about the same (4K ~5% slower).
        // REFLEKT_ONE_STEP_RGB=1 goes back to the single conversion (A/B, or if it misbehaves).
        const bool two_step = !is_rgb(dst) && is_rgb(src_fmt) && depth_of(src_fmt) > 8 && !getenv("REFLEKT_ONE_STEP_RGB");
        // The one-step conversion clipped float RGB to 0..1; the newer code passes values outside
        // it through (1.2 became Y 1023, -0.1 became Y 0). Clip first to keep the old behaviour:
        // for free on import when this is the export's only video chain and no filter of the
        // user's sees the frame first, else in the graph (float 1080p about 20% slower there).
        const auto* src_desc = av_pix_fmt_desc_get(src_fmt);
        if (two_step && src_desc && (src_desc->flags & AV_PIX_FMT_FLAG_FLOAT)) {
            const auto video_chains = std::ranges::count_if(ex->graph.chains, [](const Chain& ch) { return ch.input->type == NodeType::InputVideo; });
            if (!native && video_chains == 1 && filter_start == c.chain->filters.size()) {
                ex->import_clamp_float = true;
                ex->ctx->log.log(RK_LOG_INFO, "{}: float RGB is clipped to 0..1 on import", enc_node.label);
            } else
                tail = sws + ":flags=bicubic+unstable,format=pix_fmts=" + (fmt_has_alpha(src_fmt) ? "gbrap16le" : "gbrp16le") + ",";
        }
        if (two_step)
            tail += sws + ":flags=bicubic+unstable:in_color_matrix=auto:out_color_matrix=" + out_matrix + ":out_range=" + out_range +
                   ",format=pix_fmts=" + (fmt_has_alpha(dst) ? "yuva444p16le" : "yuv444p16le") + "," + sws +
                   ":in_color_matrix=" + out_matrix + ":out_color_matrix=" + out_matrix + ":in_range=" + out_range +
                   ":out_range=" + out_range + ",";
        else if (!is_rgb(dst))
            tail = sws + ":in_color_matrix=" + (is_rgb(src_fmt) ? "auto" : out_matrix) + ":out_color_matrix=" + out_matrix +
                   ":out_range=" + out_range + ",";
        else
            tail = sws + ",";
        tail += std::string("format=pix_fmts=") + av_get_pix_fmt_name(dst);

        c.enc.reset(checked(avcodec_alloc_context3(codec)));
        share_decode_device(ex, c.enc.get(), enc_node);
        c.enc->color_range = col.range;
        c.enc->colorspace = col.space;
        c.enc->color_primaries = col.prim;
        c.enc->color_trc = col.trc;
    } else {
        AudioIn& ai = ex->audio_in[c.host_audio];
        AVChannelLayout& src_layout = c.src_layout;
        if (av_channel_layout_copy(&src_layout, &ai.layout) < 0) throw std::bad_alloc();
        // "5.1" vs "5.1(side)" relabel (same order, different speaker labels).
        std::string want51 = in_node.str("layout51");
        if ((want51 == "5.1" || want51 == "5.1(side)") && (ai.layout_str == "5.1" || ai.layout_str == "5.1(side)") && want51 != ai.layout_str) {
            av_channel_layout_uninit(&src_layout);
            av_channel_layout_from_string(&src_layout, want51.c_str());
        }
        char lbuf[128] = {};
        av_channel_layout_describe(&src_layout, lbuf, sizeof lbuf);
        std::string args = std::format("time_base=1/{}:sample_rate={}:sample_fmt=fltp:channel_layout={}", ai.info.sample_rate,
                                       ai.info.sample_rate, lbuf);
        if (avfilter_graph_create_filter(&c.src, avfilter_get_by_name("abuffer"), "in", args.c_str(), nullptr, c.graph.get()) < 0) {
            ex->fail("Cannot create audio source filter (" + args + ").");
            return false;
        }
        AVSampleFormat sf = choose_sample_fmt(codec, enc_node.str("sampleFormat"));
        int sr = choose_sample_rate(codec, enc_node.data.value("sampleRate", json()), ai.info.sample_rate);
        std::string layout = choose_layout(codec, enc_node.str("channelLayout"), src_layout);
        tail = std::format("aformat=sample_fmts={}:sample_rates={}:channel_layouts={}", av_get_sample_fmt_name(sf), sr, layout);
        c.enc.reset(checked(avcodec_alloc_context3(codec)));
    }

    if (avfilter_graph_create_filter(&c.sink, avfilter_get_by_name(c.video ? "buffersink" : "abuffersink"), "out", nullptr, nullptr,
                                     c.graph.get()) < 0) {
        ex->fail("Cannot create sink filter.");
        return false;
    }
    std::string desc, shown;
    for (size_t i = filter_start; i < c.chain->filters.size(); ++i) {
        desc += parsed_filter_string(*c.chain->filters[i]) + ",";
        shown += filter_string(*c.chain->filters[i]) + ",";
    }
    desc += tail;
    shown += tail;
    c.graph_desc = c.chain->encoder->id + ": " + (c.fast_vuya ? "vuya_to_yuv420p," : "") + shown;

    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    outputs->name = av_strdup("in");
    outputs->filter_ctx = c.src;
    inputs->name = av_strdup("out");
    inputs->filter_ctx = c.sink;
    int r = avfilter_graph_parse_ptr(c.graph.get(), desc.c_str(), &inputs, &outputs, nullptr);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    if (r >= 0) r = avfilter_graph_config(c.graph.get(), nullptr);
    if (r < 0) {
        ex->fail("Filter graph for " + enc_node.label + " failed (" + av_err(r) + "): " + desc);
        return false;
    }
    ex->ctx->log.log(RK_LOG_INFO, "filtergraph {}", c.graph_desc);

    // ---- encoder ----
    PhaseScope ps2(RK_PHASE_OPEN);
    AVCodecContext* e = c.enc.get();
    const json& g = enc_node.data.value("global", json::object());
    if (c.video) {
        e->width = av_buffersink_get_w(c.sink);
        e->height = av_buffersink_get_h(c.sink);
        e->pix_fmt = (AVPixelFormat)av_buffersink_get_format(c.sink);
        e->sample_aspect_ratio = av_buffersink_get_sample_aspect_ratio(c.sink);
        AVRational fr = av_buffersink_get_frame_rate(c.sink);
        if (fr.num <= 0) fr = {ex->video.fps_num, ex->video.fps_den};
        e->framerate = fr;
        e->time_base = av_inv_q(fr);
        if (ex->video.field_order != RK_FIELD_PROGRESSIVE) {
            e->field_order = ex->video.field_order == RK_FIELD_TFF ? AV_FIELD_TT : AV_FIELD_BB;
            e->flags |= AV_CODEC_FLAG_INTERLACED_DCT | AV_CODEC_FLAG_INTERLACED_ME;
        }
        if (g.contains("g")) e->gop_size = int_or(g["g"], e->gop_size);
        if (g.contains("bf")) e->max_b_frames = int_or(g["bf"], e->max_b_frames);
        if (g.contains("slices")) e->slices = int_or(g["slices"], e->slices);
        if (g.contains("codecTag")) {
            std::string t = g["codecTag"].get<std::string>() + "    ";
            e->codec_tag = MKTAG(t[0], t[1], t[2], t[3]);
        }
        add_video_side_data(e, enc_node);
    } else {
        e->sample_fmt = (AVSampleFormat)av_buffersink_get_format(c.sink);
        e->sample_rate = av_buffersink_get_sample_rate(c.sink);
        av_channel_layout_uninit(&e->ch_layout);
        av_buffersink_get_ch_layout(c.sink, &e->ch_layout);
        e->time_base = {1, e->sample_rate};
    }
    // libavcodec opens an encoder on one thread unless told otherwise; ffmpeg.exe passes
    // "threads auto" itself, and so does Reflekt, so a scene behaves like the command line
    // it was written from. Measured at 1080p on an i7-8700K: ProRes HQ 7 -> 46 fps, DNxHR
    // HQX 35 -> 124, FFV1 29 -> 63, same packets. A few encoders lay the frame out by
    // thread (mpeg2video, mpeg4 and mjpeg add slices), so their files differ from a
    // one-thread encode: a scene that needs those exact bytes sets "threads": 1.
    if (g.contains("threads")) e->thread_count = int_or(g["threads"], 0);
    else e->thread_count = 0;  // 0 = one per logical core, at most 16
    for (const char* k : {"bitrate", "maxrate", "bufsize"}) {
        if (!g.contains(k)) continue;
        const char* opt = strcmp(k, "bitrate") == 0 ? "b" : k;
        if (av_opt_set(e, opt, g[k].get<std::string>().c_str(), 0) < 0)
            ex->ctx->log.log(RK_LOG_WARN, "{}: invalid {} '{}'", enc_node.label, k, g[k].get<std::string>());
    }
    if (c.video && g.contains("targetSizeMB") && g["targetSizeMB"].is_number() && !apply_target_size(ex, c, g)) return false;
    if (enc_node.data.value("allowExperimental", false)) e->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    for (auto& [t, idx] : c.outs)
        if (t->oc->oformat->flags & AVFMT_GLOBALHEADER) e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    c.src_prim = e->color_primaries;
    c.src_trc = e->color_trc;
    return true;
}

// Bits per second an audio chain adds to its file, for a size target. From the format the
// encoder actually opened (audio encoders open before size-limited video), not the preset:
// a leftover "128k" on PCM doesn't shrink uncompressed samples, and AAC's default rate
// depends on its channel layout.
int64_t audio_budget_bps(const ChainRt& a) {
    const AVCodecContext* e = a.enc.get();
    if (!e || !e->codec) return 192'000;
    const AVCodec* codec = e->codec;
    const auto raw = (int64_t)e->sample_rate * e->ch_layout.nb_channels;
    const int bits = av_get_bits_per_sample(codec->id);
    if (strncmp(codec->name, "pcm_", 4) == 0 && bits > 0) return raw * bits;
    const AVCodecDescriptor* d = avcodec_descriptor_get(codec->id);
    if (d && !(d->props & AV_CODEC_PROP_LOSSLESS)) return e->bit_rate > 0 ? e->bit_rate : 192'000;
    // Lossless compression depends on the content: budget the PCM it came from.
    const int depth = e->bits_per_raw_sample > 0 ? e->bits_per_raw_sample : 24;
    return raw * (bits > 0 ? bits : depth);
}

namespace {
std::string option_of(const Node& n, const char* key) {
    const json& o = n.data.value("options", json::object());
    return o.is_object() && o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string();
}
bool ends_with(const char* s, const char* tail) {
    const size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcmp(s + a - b, tail) == 0;
}

// The rate NVENC holds a constant-quality (VBR + cq) encode to when it is given no bitrate:
// about 0.8 x the maximum bitrate of the level it picks for the frame size and rate (HEVC main
// tier; H.264 at the base MaxBR). Measured on an RTX card with FFmpeg 8.1, cq 1 on 4 s of noise
// (which also carries NVENC's ~0.5 s start-up overshoot, see apply_target_size): HEVC 4K30
// 24.0 Mb/s (level 5, 25), 4K60 38.7 (5.1, 40), 1440p30 24.5 (5, 25), 1080p30 11.8 (4, 12),
// 1080p60 19.5 (4.1, 20), 720p30 9.6 (3.1, 10); H.264 1080p30 19.4 (4, 20), 1080p60 46.6 (4.2, 50).
// At 4K30 a 20 Mb/s max rate gave exactly the same file as none.
// A size ceiling above it would let the encoder spend more than it does with no target, so the
// ceiling is never set higher. 0 = unknown (AV1, a level the scene sets itself).
int64_t nvenc_quality_rate_bps(const AVCodecContext* e) {
    const double fps = e->framerate.num > 0 && e->framerate.den > 0 ? av_q2d(e->framerate) : 0;
    if (fps <= 0 || e->width <= 0 || e->height <= 0) return 0;
    const double pic = (double)e->width * e->height, rate = pic * fps;
    if (strcmp(e->codec->name, "hevc_nvenc") == 0) {
        struct L { double lps, size; int64_t kbps; };
        static constexpr L levels[] = {{552960, 36864, 128},           {3686400, 122880, 1500},        {7372800, 245760, 3000},
                                       {16588800, 552960, 6000},       {33177600, 983040, 10000},      {66846720, 2228224, 12000},
                                       {133693440, 2228224, 20000},    {267386880, 8912896, 25000},    {534773760, 8912896, 40000},
                                       {1069547520, 8912896, 60000},   {1069547520, 35651584, 60000},  {2139095040, 35651584, 120000},
                                       {4278190080.0, 35651584, 240000}};
        for (const L& l : levels)
            if (rate <= l.lps && pic <= l.size) return l.kbps * 800;
        return 0;
    }
    if (strcmp(e->codec->name, "h264_nvenc") == 0) {
        const double mbs = std::ceil(e->width / 16.0) * std::ceil(e->height / 16.0), mbps = mbs * fps;
        struct L { double mbps, fs; int64_t kbps; };
        static constexpr L levels[] = {{40500, 1620, 10000},   {108000, 3600, 14000},  {216000, 5120, 20000},   {245760, 8192, 20000},
                                       {522240, 8704, 50000},  {589824, 22080, 135000}, {983040, 36864, 240000}, {2073600, 36864, 240000},
                                       {4177920, 139264, 240000}, {8355840, 139264, 480000}, {16711680, 139264, 800000}};
        for (const L& l : levels)
            if (mbps <= l.mbps && mbs <= l.fs) return l.kbps * 800;
        return 0;
    }
    return 0;
}
}  // namespace

// "targetSizeMB": a ceiling for the file this video goes into (MB = 1,000,000 bytes, so a
// "10 MB" upload limit holds in MiB too), audio and container included.
//
// The guarantee comes from the encoder's rate buffer (VBV): with a ceiling of R bits/s and a
// buffer of B bits, no stretch of T seconds holds more than R*T + B bits, so the whole video is
// at most R*length + B. R is chosen so that, with the audio in the same file, a 1.5 % container
// margin and 32 KB for headers, that stays under the target.
//
// Constant quality stays on where the encoder can cap it (NVENC VBR with cq, x264/x265 and
// SVT-AV1 with crf): the file is then never larger than the same export without a target, and
// only hard scenes are held down to the ceiling. Encoders without a capped-quality mode (AMF,
// QSV, a constant QP) encode at an average just under the ceiling instead.
//
// Video streams in the same file share the smallest limit among them; validation refuses a
// file where one of them has none. export_finish checks the result (check_size_targets).
// x264 one-pass under a size target. Held to a strict ceiling (max rate x length + buffer
// within the budget) its rate control collapses on grain over flat pictures: 1 MB for 5 s of
// noisy 720p came out at 0.15-0.2 MB and smeared, in plain FFmpeg too, while a max rate a
// quarter above the average and a 2 s buffer used 90 % of it. FFmpeg's libx264 takes new
// rates between frames, so Reflekt steers it from what has been written: that roomy shape,
// aimed at what is left of the budget, and a strict ceiling for the last stretch so the file
// still lands under. Transcode re-encodes the rare file that ends up over anyway.
struct SteerRates {
    int64_t avg, max;
    int buf;
};
SteerRates steer_rates(const ChainRt::SizeSteer& s, double secs_left) {
    const double bits_left = s.bits - s.bytes * 8.0;
    const double secs = s.secs;
    constexpr double kMin = 64'000;
    // The remaining budget can get very large per second near EOF. x264 takes
    // signed integer kb/s. Capped CRF must also keep the preset's own VBV limits.
    const double max_rate = s.max_rate > 0 ? std::min<double>((double)s.max_rate, INT_MAX * 1000.0) : INT_MAX * 1000.0;
    const double max_buf = s.max_buf > 0 ? s.max_buf : INT_MAX;
    const double strict_secs = std::clamp(secs / 5, 0.5, 2.0);
    if (secs_left > strict_secs) {
        const double avg = std::min(max_rate, std::max(kMin, bits_left / secs_left));
        return {(int64_t)avg, (int64_t)std::min(avg * 1.25, max_rate), (int)std::min(2.0 * avg, max_buf)};
    }
    const double b = std::min(0.5, secs_left / 2);  // buffer, in seconds of the max rate
    const double max = std::min(max_rate, std::max(kMin, bits_left / (secs_left + b)));
    return {(int64_t)max, (int64_t)max, (int)std::min(max * b, max_buf)};
}

void steer_size(ChainRt& c) {
    auto& s = c.steer;
    AVCodecContext* e = c.enc.get();
    const double frame = e->framerate.num > 0 ? av_q2d(av_inv_q(e->framerate)) : 1.0 / 30;
    const SteerRates r = steer_rates(s, std::max(s.secs - s.out_secs, frame));
    // libx264 reconfigures on any change in kb/s; skip the small ones.
    const auto moved = [](int64_t now, int64_t want) { return std::abs((double)want - (double)now) > 0.02 * (double)std::max<int64_t>(now, 1); };
    if (e->bit_rate > 0 && moved(e->bit_rate, r.avg)) e->bit_rate = r.avg;  // 0 = capped CRF: the crf stays in charge
    if (moved(e->rc_max_rate, r.max) || moved(e->rc_buffer_size, r.buf)) {
        e->rc_max_rate = r.max;
        e->rc_buffer_size = r.buf;
    }
}

bool apply_target_size(rk_export* ex, ChainRt& c, const json& g) {
    const Node& n = *c.chain->encoder;
    AVCodecContext* e = c.enc.get();
    double mb = g["targetSizeMB"].get<double>();  // validated: a number above 0
    const rk_stream_info& v = ex->video;
    if (v.total_frames <= 0) {
        if (e->bit_rate > 0) {
            ex->ctx->log.log(RK_LOG_WARN, "{}: the host didn't say how long the export is, so the {} MB size target is ignored and the scene's bitrate used",
                             n.label, mb);
            return true;
        }
        ex->fail(n.label + ": a size target needs the length of the export, and this host doesn't give it. Set a bitrate instead.");
        return false;
    }
    const double secs = (double)v.total_frames * v.fps_den / v.fps_num;
    const char* name = e->codec->name;
    const bool x264 = strcmp(name, "libx264") == 0, x265 = strcmp(name, "libx265") == 0, svt = strcmp(name, "libsvtav1") == 0;
    const bool nv = ends_with(name, "_nvenc"), amf = ends_with(name, "_amf"), qsv = ends_with(name, "_qsv");

    // ---- rate-control mode ----
    const bool capped_quality = size_target_keeps_quality(n);
    c.size_opts.clear();
    if (!capped_quality) {
        // A bitrate encode: no quality setting may stay to override the bitrate.
        for (const char* k : {"crf", "cq", "qp", "global_quality", "qp_i", "qp_p", "qp_b", "init_qpI", "init_qpP", "init_qpB"})
            c.size_opts.push_back({k, std::nullopt});
        if (nv) c.size_opts.push_back({"rc", option_of(n, "rc") == "cbr" ? "cbr" : "vbr"});
        if (amf) c.size_opts.push_back({"rc", "vbr_peak"});  // cqp and the quality-VBR modes ignore a peak
    } else if (svt) {
        // SVT-AV1's capped CRF lets peaks run 50 % over its max rate unless told otherwise.
        const std::string own = option_of(n, "svtav1-params");
        if (own.find("mbr-overshoot-pct") == std::string::npos)
            c.size_opts.push_back({"svtav1-params", own.empty() ? "mbr-overshoot-pct=0" : own + ":mbr-overshoot-pct=0"});
    }
    // Two passes (Transcode, x264/x265) only for a bitrate encode; capped CRF needs none.
    const bool two_pass = !capped_quality && ex->pass > 0 && !ex->pass_dir.empty() && (x264 || x265) &&
                          !(g.contains("twoPass") && g["twoPass"].is_boolean() && !g["twoPass"].get<bool>());

    // ---- the budget ----
    // A small buffer: it is what the file may exceed ceiling x length by, so it comes out of
    // the budget. 1/20 of the length keeps that to about 5 %.
    double buf_secs = std::clamp(secs / 20, 0.25, 1.0);
    // The GPU encoders don't keep to the buffer they're given: NVENC (cq or not) overshoots its
    // max rate by a fixed ~0.4-0.6 s of it whatever the buffer size (4K HEVC: +8 % over 5 s,
    // +2 % over 20 s). Their reserve is at least 0.75 s.
    if (nv || amf || qsv) buf_secs = std::max(buf_secs, 0.75);
    const double scale = std::clamp(ex->size_scale, 0.05, 1.0);
    const auto video_bits = [&](double limit_mb, int64_t audio_bps, int videos) {
        return (limit_mb * 1e6 * 8 * 0.985 - 32768.0 * 8 - (double)audio_bps * secs) * scale / std::max(1, videos);
    };
    // Per file this video goes into: the smallest limit among its video streams, less that file's
    // audio, shared by its video streams. The tightest file sets the ceiling.
    double bits = INFINITY;
    int64_t audio = 0;
    const double own_mb = mb;
    for (auto& [t, idx] : c.outs) {
        int64_t sum = 0;
        int videos = 0;
        double file_mb = own_mb;
        for (auto& o : ex->chains)
            for (auto& [t2, i2] : o->outs)
                if (t2 == t) {
                    if (o->video) {
                        ++videos;
                        if (const double m = size_target_mb(*o->chain->encoder); m > 0) file_mb = std::min(file_mb, m);
                    } else if (o->host_audio >= 0) {
                        sum += audio_budget_bps(*o);
                    }
                }
        if (const double b = video_bits(file_mb, sum, videos); b < bits) { bits = b; audio = sum; mb = file_mb; }
    }
    if (!std::isfinite(bits)) bits = video_bits(own_mb, 0, 1);
    const double rate = bits / (secs + buf_secs);
    if (!std::isfinite(rate) || rate >= (double)INT64_MAX) {
        ex->fail(n.label + ": the size target is too large for this clip. Lower it or remove the limit.");
        return false;
    }
    constexpr int64_t kMinVideo = 64'000;
    if (rate < kMinVideo) {
        ex->fail(std::format("{}: {} MB can't hold {:.0f} s of video with {} kb/s of audio. Raise the size target, lower the audio bitrate or "
                             "export a shorter clip.", n.label, mb, secs, audio / 1000));
        return false;
    }
    // Capped quality must not spend more than the same preset without a target: the scene's own
    // max rate, else (NVENC) the rate NVENC would hold it to.
    int64_t ceiling = (int64_t)rate;
    int64_t quality_rate = capped_quality ? e->rc_max_rate : 0;
    const int quality_buf = quality_rate > 0 ? e->rc_buffer_size : 0;
    if (capped_quality && quality_rate <= 0 && nv && option_of(n, "level").empty())
        quality_rate = nvenc_quality_rate_bps(e);
    const bool held_by_quality = quality_rate > 0 && quality_rate < ceiling;
    if (held_by_quality) ceiling = quality_rate;
    e->rc_max_rate = ceiling;
    e->rc_buffer_size = (int)std::min(quality_buf > 0 ? (double)quality_buf : (double)INT_MAX, ceiling * buf_secs);
    if (capped_quality) {
        e->bit_rate = 0;  // the quality setting decides; the ceiling only holds hard scenes down
    } else {
        e->bit_rate = ceiling;  // the average may use it all: the buffer still bounds the file
        // SVT-AV1 takes a max rate only with crf ("capped CRF") and refuses to open otherwise;
        // its one-pass VBR also lets the rate sag far below the target (CI: 70 % of a 10 s
        // budget used), which undershoot-pct=0 corrects (83 %, never over).
        if (svt) {
            e->rc_max_rate = 0;
            e->bit_rate = ceiling - ceiling / 10;
            if (const std::string own = option_of(n, "svtav1-params"); own.find("undershoot-pct") == std::string::npos)
                c.size_opts.push_back({"svtav1-params", own.empty() ? "undershoot-pct=0" : own + ":undershoot-pct=0"});
        }
    }
    // x264 one-pass: steered between frames instead (see steer_rates).
    if (x264 && !two_pass && !held_by_quality) {
        c.steer = {true, bits, secs, 0, 0.0, quality_rate, quality_buf};
        const SteerRates r = steer_rates(c.steer, secs);
        if (!capped_quality) e->bit_rate = r.avg;
        e->rc_max_rate = r.max;
        e->rc_buffer_size = r.buf;
    }
    if (two_pass) {
        // The encoder's own statistics file: written in pass 1 (x264 with its fast first-pass
        // settings), read in pass 2. One per encoder node; the folder goes when the job ends.
        // IDs are arbitrary scene text, not filesystem components. The resolved
        // chain index is unique within this job and stable across its two passes.
        const std::string stats = std::format("{}/{}.stats", ex->pass_dir, c.chain - ex->graph.chains.data());
        e->flags |= ex->pass == 1 ? AV_CODEC_FLAG_PASS1 : AV_CODEC_FLAG_PASS2;
        const char* key = x264 ? "stats" : "x265-stats";
        if (int r = av_opt_set(e->priv_data, key, stats.c_str(), 0); r < 0) {
            ex->fail(n.label + ": cannot set the two-pass statistics file: " + av_err(r));
            return false;
        }
        c.size_opts.emplace_back(key, std::nullopt);  // scene options must not override this job's file
    }
    ex->ctx->log.log(RK_LOG_INFO, "{}: at most {} MB over {:.1f} s: video {} ceiling {} kb/s, buffer {:.1f} s, audio {} kb/s{}{}{}{}", n.label, mb, secs,
                     capped_quality ? "constant quality with a" : "bitrate with a", ceiling / 1000, buf_secs, audio / 1000,
                     c.steer.on ? std::format(" (x264: steered from what is written, starting at {} kb/s with room to {}, strict for the end)",
                                              e->bit_rate > 0 ? e->bit_rate / 1000 : e->rc_max_rate * 4 / 5000, e->rc_max_rate / 1000)
                                : "",
                     two_pass ? std::format(" (two-pass, pass {})", ex->pass) : std::string(),
                     scale < 1 ? std::format(" (budget x{:.2f} after an oversize result)", scale) : std::string(),
                     held_by_quality ? " (the preset's own limit, lower than the target needs)" : "");
    return true;
}

// After an encoder refused to open: find the scene option it can't take (FFmpeg only
// says "Invalid argument") by setting each one alone on a scratch context.
std::string explain_bad_option(const AVCodec* codec, const json& options) {
    if (!options.is_object()) return {};
    for (auto& [k, v] : options.items()) {
        if (!v.is_string()) continue;
        CodecCtxPtr probe(avcodec_alloc_context3(codec));
        if (!probe) return {};
        if (av_opt_set(probe.get(), k.c_str(), v.get<std::string>().c_str(), AV_OPT_SEARCH_CHILDREN) >= 0) continue;
        std::string hint;
        if (const AVOption* o = av_opt_find(probe.get(), k.c_str(), nullptr, 0, AV_OPT_SEARCH_CHILDREN)) {
            if (o->type == AV_OPT_TYPE_INT || o->type == AV_OPT_TYPE_INT64 || o->type == AV_OPT_TYPE_FLOAT || o->type == AV_OPT_TYPE_DOUBLE)
                hint = std::format(" (expects a number from {} to {})", o->min, o->max);
            else if (o->unit) {
                std::string names;
                for (const AVOption* c = o; (c = av_opt_next(probe.get(), c));)
                    if (c->type == AV_OPT_TYPE_CONST && c->unit && strcmp(c->unit, o->unit) == 0) names += (names.empty() ? "" : ", ") + std::string(c->name);
                if (!names.empty()) hint = " (one of: " + names + ")";
            }
        }
        return std::format(". Option {} = \"{}\" isn't valid for {}{}", k, v.get<std::string>(), codec->name, hint);
    }
    return {};
}

// Runs on the chain's worker. Media Foundation encoders (h264_mf, ...) call
// CoInitializeEx/MFStartup in open and MFShutdown/CoUninitialize in close on the
// calling thread; on an STA host thread the init fails but the uninit still
// runs and tears down the host's COM. So open and free never run there.
bool open_encoder(rk_export* ex, ChainRt& c) {
    PhaseScope ps(RK_PHASE_OPEN);
    const Node& enc_node = *c.chain->encoder;
    AVCodecContext* e = c.enc.get();
    const AVCodec* codec = e->codec;
    AVDictionary* opts = dict_from(enc_node.data.value("options", json::object()));
    for (const auto& [k, v] : c.size_opts) av_dict_set(&opts, k.c_str(), v ? v->c_str() : nullptr, 0);
    int r = avcodec_open2(e, codec, &opts);
    if (opts) {
        ex->ctx->log.log(RK_LOG_WARN, "{}: options not recognised by {}: {}", enc_node.label, codec->name, leftover(opts));
        av_dict_free(&opts);
    }
    if (r < 0) {
        std::string why = explain_bad_option(codec, enc_node.data.value("options", json::object()));
        // The usual reason with nothing wrong in the options: a 4:2:0 or 4:2:2 format and an odd
        // frame size (libx264 only tells its own log "width not divisible by 2").
        if (const AVPixFmtDescriptor* d = c.video && why.empty() ? av_pix_fmt_desc_get(e->pix_fmt) : nullptr)
            if ((d->log2_chroma_w && e->width % 2) || (d->log2_chroma_h && e->height % 2))
                why = std::format(". {}x{} isn't an even size, which {} needs: change the frame size, or add a scale or pad filter",
                                  e->width, e->height, d->name);
        ex->fail("Cannot open encoder " + std::string(codec->name) + " for " + enc_node.label + ": " + av_err(r) + why);
        return false;
    }
    if (c.video)
        ex->ctx->log.log(RK_LOG_INFO, "open {} {} {}x{} {}/{} fps range={} matrix={} primaries={} trc={}", codec->name,
                         av_get_pix_fmt_name(e->pix_fmt), e->width, e->height, e->framerate.num, e->framerate.den,
                         av_color_range_name(e->color_range), av_color_space_name(e->colorspace),
                         av_color_primaries_name(e->color_primaries), av_color_transfer_name(e->color_trc));
    else {
        char lb[128] = {};
        av_channel_layout_describe(&e->ch_layout, lb, sizeof lb);
        ex->ctx->log.log(RK_LOG_INFO, "open {} {} {} Hz {} frame_size={}", codec->name, av_get_sample_fmt_name(e->sample_fmt),
                         e->sample_rate, lb, e->frame_size);
        if (e->frame_size > 0 && !(codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE))
            av_buffersink_set_frame_size(c.sink, e->frame_size);
    }
    return true;
}

// ---------------------------------------------------------------- worker

// Lets FFmpeg abort a blocking connect/read/write on cancel, on failure, or when
// a non-fatal network output has been given up on.
int io_interrupt(void* opaque) {
    auto* t = static_cast<MuxTarget*>(opaque);
    return t->dead || (t->ex && (t->ex->cancelled || t->ex->failed)) ? 1 : 0;
}

// A real-time output may send this much of the video ahead of the clock (as ffmpeg's
// -readrate_initial_burst does), so the server has something to start from.
constexpr std::chrono::milliseconds kRealtimeBurst{500};
// A non-fatal real-time output this far behind the clock, with its queue filling up,
// is a server that can't keep up: it's dropped rather than slowing every output down.
constexpr std::chrono::seconds kRealtimeGiveUp{5};

// Network writer: drains the target's packet queue so a slow server only ever
// delays its own output. A real-time output sends each packet when the clock reaches
// its time in the video, counted from the first packet.
void network_writer(rk_export* ex, MuxTarget* t) {
    Logger::set_current_phase(RK_PHASE_ENCODE);
    PacketPtr p;
    bool anchored = false;
    Clock::time_point wall0;
    double media0 = 0;
    while (t->packets->pop(p)) {
        if (t->dead || ex->cancelled || ex->failed) continue;  // drain without writing
        if (t->realtime && !ex->cancelled && !ex->failed) {
            const int64_t ts = p->dts != AV_NOPTS_VALUE ? p->dts : p->pts;
            if (ts != AV_NOPTS_VALUE) {
                const double media = ts * av_q2d(t->oc->streams[p->stream_index]->time_base);
                if (!anchored) {
                    anchored = true;
                    wall0 = Clock::now();
                    media0 = media;
                }
                const auto due = wall0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(media - media0)) -
                                 kRealtimeBurst;
                // Short sleeps, so a cancel or a failure isn't held up by a long wait.
                for (auto now = Clock::now(); now < due; now = Clock::now()) {
                    if (ex->cancelled || ex->failed || t->dead) break;
                    std::this_thread::sleep_for(std::min<Clock::duration>(due - now, std::chrono::milliseconds(50)));
                }
                if (!t->fail_on_error && Clock::now() - due > kRealtimeGiveUp && t->packets->size() > t->packets->capacity() / 2) {
                    t->dead = true;
                    ex->ctx->log.log(RK_LOG_WARN, "output {} can't keep up with real time ({} s behind); continuing without it", t->url,
                                     std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - due).count());
                    continue;
                }
            }
        }
        if (ex->cancelled || ex->failed || t->dead) continue;  // cancelled during the pacing wait
        std::lock_guard lk(t->mu);
        int r = av_interleaved_write_frame(t->oc, p.get());
        p.reset();
        if (r < 0) {
            if (t->fail_on_error) {
                ex->fail("Writing to " + t->url + " failed: " + av_err(r));
                // fail() closes the chains' queues, not this one: an encoder waiting for room
                // in it (the server was slow before it failed) would wait forever, and with it
                // export_finish and export_destroy.
                t->packets->close();
                return;
            }
            t->dead = true;
            ex->ctx->log.log(RK_LOG_WARN, "output {} failed ({}); continuing without it", t->url, av_err(r));
        }
    }
}

bool write_packet(rk_export* ex, ChainRt& c, AVPacket* pkt) {
    if (c.steer.on) {
        c.steer.bytes += pkt->size;
        if (pkt->pts != AV_NOPTS_VALUE)
            c.steer.out_secs = std::max(c.steer.out_secs, (pkt->pts + std::max<int64_t>(pkt->duration, 1)) * av_q2d(c.enc->time_base));
    }
    for (auto& [t, idx] : c.outs) {
        if (t->dead) continue;
        PacketPtr p(av_packet_clone(pkt));
        if (!p) {
            ex->fail("Out of memory writing " + t->url + ".");
            return false;
        }
        p->stream_index = idx;
        AVStream* st = t->oc->streams[idx];
        av_packet_rescale_ts(p.get(), c.enc->time_base, st->time_base);
        if (t->packets) {
            if (t->fail_on_error) {
                // The export depends on this output: wait for it (back-pressure).
                if (!t->packets->push(std::move(p))) return false;
            } else if (t->realtime) {
                // Sending at real-time pace holds the queue full on purpose: wait for room. A
                // server that falls behind is dropped by the writer, which then drains the
                // queue, so this never waits on a dead output.
                t->packets->push(std::move(p));
            } else if (!t->packets->try_push(std::move(p))) {
                t->dead = true;
                t->packets->close();
                ex->ctx->log.log(RK_LOG_WARN, "output {} can't keep up (send queue full); continuing without it", t->url);
            }
            continue;
        }
        std::lock_guard lk(t->mu);
        int r = av_interleaved_write_frame(t->oc, p.get());
        if (r < 0) {
            if (t->fail_on_error) {
                ex->fail("Writing to " + t->url + " failed: " + av_err(r));
                return false;
            }
            t->dead = true;
            ex->ctx->log.log(RK_LOG_WARN, "output {} failed ({}); continuing without it", t->url, av_err(r));
        }
    }
    return true;
}

bool drain_encoder(rk_export* ex, ChainRt& c) {
    PacketPtr pkt = make_packet();
    if (!pkt) {
        ex->fail("Out of memory receiving an encoded packet.");
        return false;
    }
    while (true) {
        int r = avcodec_receive_packet(c.enc.get(), pkt.get());
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
        if (r < 0) {
            ex->fail(std::string("Encoder ") + c.enc->codec->name + " failed: " + av_err(r));
            return false;
        }
        bool ok = write_packet(ex, c, pkt.get());
        av_packet_unref(pkt.get());
        if (!ok) return false;
    }
}

bool encode_frame(rk_export* ex, ChainRt& c, AVFrame* f) {
    const auto t0 = Clock::now();
    if (f && c.steer.on) steer_size(c);
    int r = avcodec_send_frame(c.enc.get(), f);
    if (r < 0 && r != AVERROR_EOF) {
        ex->fail(std::string("Encoder ") + c.enc->codec->name + " rejected a frame: " + av_err(r));
        return false;
    }
    if (f) c.frames_out++;
    const bool ok = drain_encoder(ex, c);
    c.encode_ms += ms_since(t0);
    return ok;
}

// Hands every frame the sink has ready to `emit` (the encoder, or the queue in front of it).
template <class Emit>
bool drain_sink(rk_export* ex, ChainRt& c, Emit&& emit) {
    AVRational tb = av_buffersink_get_time_base(c.sink);
    while (true) {
        FramePtr f = make_frame();
        if (!f) {
            ex->fail("Out of memory in the filter graph.");
            return false;
        }
        int r = av_buffersink_get_frame(c.sink, f.get());
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
        if (r < 0) {
            ex->fail("Filter graph failed: " + av_err(r));
            return false;
        }
        if (f->pts != AV_NOPTS_VALUE) f->pts = av_rescale_q(f->pts, tb, c.enc->time_base);
        if (c.video) f->pict_type = AV_PICTURE_TYPE_NONE;
        if (!emit(std::move(f))) return false;
    }
}

// Pops host frames, runs them through the filter graph and flushes it at the end.
template <class Emit>
bool filter_loop(rk_export* ex, ChainRt& c, Emit&& emit) {
    FramePtr f;
    while (c.queue.pop(f)) {
        if (ex->cancelled || ex->failed) return false;
        const auto t0 = Clock::now();
        if (c.fast_vuya && f->format == AV_PIX_FMT_VUYA) {  // not already converted in the push call
            FramePtr y = make_frame();
            if (y) {
                y->format = AV_PIX_FMT_YUV420P;
                y->width = f->width;
                y->height = f->height;
            }
            if (!y || !c.vuya_pool.get_buffer(y.get())) {
                ex->fail("Out of memory converting a video frame.");
                return false;
            }
            if (!c.vuya) c.vuya = std::make_unique<Vuya420Converter>(vuya_threads());
            c.vuya->convert(f.get(), y.get());
            av_frame_copy_props(y.get(), f.get());
            f = std::move(y);
        }
        int r = av_buffersrc_add_frame_flags(c.src, f.get(), 0);
        f.reset();
        if (r < 0) {
            ex->fail("Feeding the filter graph failed: " + av_err(r));
            return false;
        }
        const bool ok = drain_sink(ex, c, emit);
        c.filter_ms += ms_since(t0);  // includes emit; encode_loop subtracts its waits
        if (!ok) return false;
    }
    if (ex->cancelled || ex->failed) return false;
    Logger::set_current_phase(RK_PHASE_PRE_CLOSE);
    const auto t0 = Clock::now();
    if (int r = av_buffersrc_add_frame_flags(c.src, nullptr, 0); r < 0) {
        ex->fail("Flushing the filter graph failed: " + av_err(r));
        return false;
    }
    const bool ok = drain_sink(ex, c, emit);
    c.filter_ms += ms_since(t0);  // frames held until EOF (tpad, reverse...) are emitted here
    return ok;
}

void encode_loop(rk_export* ex, ChainRt* c) {
    Logger::set_current_phase(RK_PHASE_ENCODE);
    if (!c->video) {
        // Audio is cheap to filter: one thread does both.
        if (filter_loop(ex, *c, [&](FramePtr f) { return encode_frame(ex, *c, f.get()); })) encode_frame(ex, *c, nullptr);
        return;
    }
    // Video: the filter graph (the colour conversion, swscale on the CPU) runs on a
    // thread of its own, so it overlaps the encoder's send_frame (NVENC's frame upload
    // and submit) instead of adding to it. Run serially, 1080p60 VUYA -> h264_nvenc
    // topped out at ~340 fps however fast the NVENC preset was.
    BoundedQueue<FramePtr> filtered(4);
    std::atomic<bool> filter_ok{false};
    std::thread filter([&] {
        Logger::set_current_phase(RK_PHASE_ENCODE);
        filter_ok = filter_loop(ex, *c, [&](FramePtr f) {
            const auto t0 = Clock::now();
            const bool pushed = filtered.push(std::move(f));
            const double waited = ms_since(t0);
            c->filter_wait_ms += waited;
            c->filter_ms -= waited;
            return pushed;
        });
        c->filter_cpu_ms = thread_cpu_ms();
        filtered.close();
    });
    FramePtr f;
    bool enc_ok = true;
    while (filtered.pop(f)) {
        if (ex->cancelled || ex->failed || !encode_frame(ex, *c, f.get())) {
            enc_ok = false;
            break;
        }
        f.reset();
    }
    if (!enc_ok) {
        // Unblock the filter thread: a failed encode already called fail(), which
        // closed c->queue; closing `filtered` releases a push waiting for room.
        filtered.close();
    }
    filter.join();
    if (enc_ok && filter_ok && !ex->cancelled && !ex->failed) encode_frame(ex, *c, nullptr);
}

// The encoder's whole lifetime: open (result reported through `opened`), encode
// until the queue closes, flush, free. Begin's failure paths call fail(), which
// closes the queue, so an opened encoder is freed here on every path.
void worker_main(rk_export* ex, ChainRt* c, std::promise<bool> opened) {
    struct CpuTime {  // destroyed last: counts freeing the encoder too
        ChainRt* c;
        ~CpuTime() { c->worker_cpu_ms = thread_cpu_ms(); }
    } cpu_time{c};
    struct FreeEncoder {
        ChainRt* c;
        ~FreeEncoder() { c->enc.reset(); }
    } free_enc{c};
    bool ok = open_encoder(ex, *c);
    opened.set_value(ok);
    if (ok) encode_loop(ex, c);
}

// Starts the chain's worker and waits until it has opened the encoder.
bool start_worker(rk_export* ex, ChainRt& c) {
    std::promise<bool> opened;
    auto res = opened.get_future();
    c.worker = std::thread(worker_main, ex, &c, std::move(opened));
    return res.get();
}

std::filesystem::path output_path(const std::string& path) {
#ifdef _WIN32
    return std::filesystem::path(long_path(widen(path)));
#else
    return std::filesystem::path(path);
#endif
}

// Inspect without following symlinks/reparse points. Never replace a directory, indirection,
// or a file that changed identity or was edited while the encode ran.
bool read_output_version(const std::filesystem::path& path, MuxTarget::OutputVersion& version, std::error_code& ec, [[maybe_unused]] bool preflight = false) {
    version = {};
    ec.clear();
#ifdef _WIN32
    // Request replacement access without changing the file. An attributes-only
    // open bypasses Windows sharing checks, even on an exclusively locked file.
    const DWORD access = FILE_READ_ATTRIBUTES | (preflight ? DELETE : 0);
    HANDLE f = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return true;
        ec.assign((int)error, std::system_category()); return false;
    }
    BY_HANDLE_FILE_INFORMATION id{};
    FILE_BASIC_INFO basic{};
    const bool got = GetFileInformationByHandle(f, &id) && GetFileInformationByHandleEx(f, FileBasicInfo, &basic, sizeof basic);
    const auto error = got ? ERROR_SUCCESS : GetLastError();
    CloseHandle(f);
    if (!got) { ec.assign((int)error, std::system_category()); return false; }
    if (id.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) {
        ec = std::make_error_code(std::errc::invalid_argument); return false;
    }
    version.stamp = {id.dwVolumeSerialNumber, (uint64_t(id.nFileIndexHigh) << 32) | id.nFileIndexLow,
                     (uint64_t(id.nFileSizeHigh) << 32) | id.nFileSizeLow, uint64_t(basic.CreationTime.QuadPart),
                     uint64_t(basic.LastWriteTime.QuadPart), uint64_t(basic.ChangeTime.QuadPart), id.dwFileAttributes};
#else
    struct stat st{};
    if (lstat(path.c_str(), &st) != 0) {
        if (errno == ENOENT) return true;
        ec.assign(errno, std::generic_category()); return false;
    }
    if (!S_ISREG(st.st_mode)) { ec = std::make_error_code(std::errc::invalid_argument); return false; }
#ifdef __APPLE__
    const auto mt = st.st_mtimespec, ct = st.st_ctimespec;
#else
    const auto mt = st.st_mtim, ct = st.st_ctim;
#endif
    version.stamp = {uint64_t(st.st_dev), uint64_t(st.st_ino), uint64_t(st.st_size),
                     uint64_t(mt.tv_sec), uint64_t(mt.tv_nsec), uint64_t(ct.tv_sec), uint64_t(ct.tv_nsec), uint64_t(st.st_mode)};
#endif
    version.exists = true;
    return true;
}

bool stage_output(MuxTarget& t, std::string& io, std::error_code& ec) {
    std::error_code path_error;
    auto absolute = std::filesystem::absolute(output_path(t.url), path_error);
    if (path_error) { ec = path_error; return false; }
    t.output_path = std::move(absolute);
    if (!read_output_version(t.output_path, t.initial_output, ec, true)) return false;
    std::random_device random;
    for (int attempt = 0; attempt < 12; ++attempt) {
        auto dir = t.output_path.parent_path() / std::format(".reflekt-{:08x}-{:08x}.partial", random(), random());
        auto file = dir / t.output_path.filename();   // preserve filename/extension and MOV fast-start lookup
#ifdef _WIN32
        dir = long_path(dir.wstring());
        file = long_path(file.wstring());
#endif
#ifdef _WIN32
        const bool made = CreateDirectoryW(dir.c_str(), nullptr) != 0;
        const auto error = made ? ERROR_SUCCESS : GetLastError();
        if (!made && error != ERROR_ALREADY_EXISTS) { ec.assign((int)error, std::system_category()); return false; }
#else
        const bool made = mkdir(dir.c_str(), 0700) == 0;
        if (!made && errno != EEXIST) { ec.assign(errno, std::generic_category()); return false; }
#endif
        if (!made) continue;
        t.staging_dir = std::move(dir);  // ownership starts only after exclusive creation
        t.staging_path = std::move(file);
#ifdef _WIN32
        io = narrow(t.staging_path.wstring());
#else
        io = t.staging_path.string();
#endif
        return true;
    }
    ec = std::make_error_code(std::errc::file_exists);
    return false;
}

void remove_stage(MuxTarget& t) noexcept {
    // Remove only the one known file and our empty directory. Never sweep neighboring exports.
    std::error_code ec;
    if (!t.staging_path.empty()) {
        std::filesystem::remove(t.staging_path, ec);
        if (!ec) t.staging_path.clear();
    }
    if (t.staging_path.empty() && !t.staging_dir.empty()) {
        std::filesystem::remove(t.staging_dir, ec);
        if (!ec) t.staging_dir.clear();
    }
}

std::mutex file_publish_mu;  // two finishes in this process cannot both pass the same snapshot

bool destination_unchanged(MuxTarget& t, std::error_code& ec) {
    MuxTarget::OutputVersion now;
    if (!read_output_version(t.output_path, now, ec)) return false;
    if (now == t.initial_output) return true;
    ec = std::make_error_code(std::errc::file_exists);
    return false;
}

bool commit_output(MuxTarget& t, std::error_code& ec) {
    if (!destination_unchanged(t, ec)) return false;
#ifdef _WIN32
    if (!MoveFileExW(t.staging_path.c_str(), t.output_path.c_str(), t.initial_output.exists ? MOVEFILE_REPLACE_EXISTING : 0)) {
        ec.assign((int)GetLastError(), std::system_category()); return false;
    }
#else
    if (t.initial_output.exists) {
        if (rename(t.staging_path.c_str(), t.output_path.c_str()) != 0) { ec.assign(errno, std::generic_category()); return false; }
    } else {
        // link() refuses any file created during the check-to-publish interval, unlike rename().
        if (link(t.staging_path.c_str(), t.output_path.c_str()) != 0) { ec.assign(errno, std::generic_category()); return false; }
    }
#endif
    remove_stage(t);
    return true;
}

bool publish_outputs(rk_export* ex) {
    const std::lock_guard serial(file_publish_mu);
    std::error_code ec;
    // Detect known collisions before committing any output. The rename itself is per file.
    for (auto& t : ex->targets)
        if (t->created_file && !destination_unchanged(*t, ec)) {
            ex->fail("Output changed during export or cannot be inspected: " + t->url + " (" + ec.message() + ")");
            return false;
        }
    for (auto& t : ex->targets)
        if (t->created_file && !commit_output(*t, ec)) {
            ex->fail("Cannot publish output " + t->url + ": " + ec.message());
            return false;
        }
    return true;
}

void close_targets(rk_export* ex, bool write_trailer) {
    PhaseScope ps(RK_PHASE_CLOSE);
    for (auto& t : ex->targets) {
        t->stop_writer();  // flushes what the network writer still holds
        std::lock_guard lk(t->mu);  // export_progress reads oc->pb under it, possibly from another thread
        if (!t->oc) continue;
        if (write_trailer && t->header_written && !t->dead) {
            int r = av_write_trailer(t->oc);
            if (r < 0) {
                if (t->fail_on_error) ex->fail("Finalising " + t->url + " failed: " + av_err(r));
                else ex->ctx->log.log(RK_LOG_WARN, "finalising {} failed: {}", t->url, av_err(r));
            }
        }
        if (!(t->oc->oformat->flags & AVFMT_NOFILE) && t->oc->pb) {
            t->final_bytes = std::max<int64_t>(0, avio_tell(t->oc->pb));
            const int r = avio_closep(&t->oc->pb);
            if (write_trailer && r >= 0 && t->created_file) {
                // A seekable muxer may finish by patching headers, away from EOF.
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(t->staging_path, ec);
                if (!ec) t->final_bytes = (int64_t)bytes;
                else ex->fail("Cannot check the completed output " + t->url + ": " + ec.message());
            }
            if (write_trailer && r < 0 && !t->dead) {
                if (t->fail_on_error) ex->fail("Closing " + t->url + " failed: " + av_err(r));
                else ex->ctx->log.log(RK_LOG_WARN, "closing {} failed: {}", t->url, av_err(r));
            }
        }
        avformat_free_context(t->oc);
        t->oc = nullptr;
    }
}

void delete_partial_files(rk_export* ex) {
    for (auto& t : ex->targets) remove_stage(*t);
}

// After a successful export: tokens describing the result, then each enabled
// post-process node in scene order.
void run_postprocessing(rk_export* ex, int64_t video_frames) {
    if (ex->graph.postprocess.empty() || (ex->flags & RK_EXPORT_NULL_OUTPUT) || ex->pass == 1) return;
    TokenContext tc = ex->tokens;
    std::string first_file;
    for (auto& t : ex->targets)
        if (t->is_file && t->created_file) { first_file = t->url; break; }
    double duration = 0;
    if (ex->has_video && video_frames > 0) duration = (double)video_frames * ex->video.fps_den / ex->video.fps_num;
    else if (!ex->audio_in.empty() && ex->audio_in[0].info.sample_rate > 0)
        duration = (double)ex->audio_in[0].next_pts / ex->audio_in[0].info.sample_rate;
    std::filesystem::path fp(widen(first_file));
    std::error_code ec;
    auto size = first_file.empty() ? 0 : std::filesystem::file_size(long_path(fp.wstring()), ec);
    tc.extra["output_path"] = first_file;
    tc.extra["output_dir"] = first_file.empty() ? "" : narrow(fp.parent_path().wstring());
    tc.extra["output_name"] = first_file.empty() ? "" : narrow(fp.filename().wstring());
    tc.extra["duration"] = std::format("{:.3f}", duration);
    tc.extra["size_bytes"] = std::to_string(ec ? 0 : size);
    tc.extra["frames"] = std::to_string(video_frames);
    for (auto* n : ex->graph.postprocess) run_postprocess(ex->ctx, *n, tc);
}

void join_workers(rk_export* ex) {
    for (auto& c : ex->chains) {
        c->queue.close();
        if (c->worker.joinable()) c->worker.join();
    }
}

}  // namespace

MuxTarget::~MuxTarget() {
    stop_writer();
    remove_stage(*this);
}

// ---------------------------------------------------------------- public

namespace {

// Existing files can have more than one name (links). Also compare names before
// opening the first output: neither output need exist yet.
bool same_file(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec)) return true;
    auto left = std::filesystem::absolute(a, ec);
    if (ec) return a == b;
    auto right = std::filesystem::absolute(b, ec);
    if (ec) return a == b;
#ifdef _WIN32
    return CompareStringOrdinal(left.lexically_normal().c_str(), -1, right.lexically_normal().c_str(), -1, TRUE) == CSTR_EQUAL;
#else
    return left.lexically_normal() == right.lexically_normal();
#endif
}

// export_begin's body. Every path that returns a handle hands `ex` to *out; export_begin
// cleans up if a scene value of the wrong type throws part-way.
rk_result begin_export(rk_context* ctx, const rk_export_desc* d, std::unique_ptr<rk_export>& ex, rk_export** out, const std::string& input_path) {
    // Input problems are reported through rk_context_last_error (no export handle exists yet).
    auto bad_input = [ctx](const std::string& msg) {
        ctx->log.log(RK_LOG_ERROR, "{}", msg);
        ctx->returned().last_error = msg;
        return RK_E_INVALID_ARG;
    };
    ex->scene = d->scene->scene;
    ex->host_path = d->host_output_path ? d->host_output_path : "";
    ex->flags = d->flags;
    if (d->video) {
        if (d->video->struct_size < sizeof(rk_stream_info)) return bad_input("Incomplete video settings from the host.");
        ex->has_video = true;
        ex->video = *d->video;
        if (ex->video.fps_num <= 0 || ex->video.fps_den <= 0 || ex->video.width <= 0 || ex->video.height <= 0) {
            return bad_input(std::format("Invalid video settings from the host: {}x{} at {}/{} fps.", ex->video.width, ex->video.height,
                                         ex->video.fps_num, ex->video.fps_den));
        }
        if (ex->video.timebase_num <= 0 || ex->video.timebase_den <= 0) {
            ex->video.timebase_num = ex->video.fps_den;
            ex->video.timebase_den = ex->video.fps_num;
        }
        if (ex->native_fmt == AV_PIX_FMT_NONE && host_av_format(ex->video.pixel_format) == AV_PIX_FMT_NONE) {
            return bad_input(std::format("The host's pixel format ({}) is not supported.", (int)ex->video.pixel_format));
        }
    }
    if (d->audio_count && !d->audio) return bad_input("The host supplied an audio count but no audio inputs.");
    if (d->chapter_count && !d->chapters) return bad_input("The host supplied a chapter count but no chapters.");
    for (uint32_t i = 0; i < d->audio_count; ++i) {
        if (d->audio[i].struct_size < sizeof(rk_audio_info)) return bad_input("Incomplete audio settings from the host.");
        AudioIn& ai = ex->audio_in.emplace_back();
        ai.info = d->audio[i];
        ai.layout_str = ai.info.channel_layout ? ai.info.channel_layout : "";
        if (ai.layout_str.empty() || av_channel_layout_from_string(&ai.layout, ai.layout_str.c_str()) < 0) {
            av_channel_layout_default(&ai.layout, ai.info.channels);
            char b[64] = {};
            av_channel_layout_describe(&ai.layout, b, sizeof b);
            ai.layout_str = b;
        }
        if (ai.info.channels <= 0 || ai.layout.nb_channels != ai.info.channels || ai.info.sample_rate <= 0) {
            return bad_input(std::format("Invalid audio settings from the host (input {}): {} channels, layout '{}', {} Hz.", i,
                                         ai.info.channels, ai.layout_str, ai.info.sample_rate));
        }
    }
    for (uint32_t i = 0; i < d->chapter_count; ++i) {
        if (d->chapters[i].struct_size < sizeof(rk_chapter)) return bad_input("Incomplete chapter settings from the host.");
        ex->chapter_titles.push_back(d->chapters[i].title ? d->chapters[i].title : "");
        ex->chapters.push_back(d->chapters[i]);
    }

    ctx->log.log(RK_LOG_INFO, "export scene '{}' rev {} (schema v{}) -> '{}'", ex->scene.name, ex->scene.revision,
                 ex->scene.schemaVersion, ex->host_path);
    ctx->log.log(RK_LOG_INFO, "system {}", system_info_json(ctx));

    // A hardware encoder that can't run on this PC gives way to the same codec on another
    // (fallback.h); the export then runs, and is checked, with the encoder that takes its place.
    for (const auto& sub : apply_encoder_fallbacks(ctx, ex->scene))
        ctx->log.log(RK_LOG_WARN, "[I_ENCODER_FALLBACK] {}: {}", sub.nodeId, encoder_fallback_message(sub));
    auto findings = validate_scene(ctx, ex->scene, ex->has_video ? &ex->video : nullptr, d->audio_count ? d->audio : nullptr);
    std::string errors;
    for (auto& f : findings) {
        // Scene Test discards file output, so where a file would have gone needs no approval
        // (network outputs still send, so they still need it).
        if ((ex->flags & RK_EXPORT_NULL_OUTPUT) && f.code == "E_OUTPUT_UNAPPROVED") {
            const Node* n = ex->scene.find(f.nodeId);
            if (n && n->type == NodeType::OutputFile) continue;
        }
        rk_log_level l = f.severity == Severity::Error ? RK_LOG_ERROR : f.severity == Severity::Warning ? RK_LOG_WARN : RK_LOG_INFO;
        ctx->log.log(l, "[{}] {}: {}", f.code, f.nodeId, f.message);
        if (f.severity == Severity::Error) errors += (errors.empty() ? "" : "\n") + f.message;
    }
    if (!errors.empty()) {
        ex->error = errors;
        *out = ex.release();
        return RK_E_SCENE_INVALID;
    }

    ex->graph = resolve_graph(ex->scene);

    // ---- map chains to host streams; drop the ones the host doesn't provide ----
    PhaseScope ps_init(RK_PHASE_INIT);
    ex->import_alpha = false;
    if (ex->has_video && ex->native_fmt == AV_PIX_FMT_NONE) {
        for (const Chain& ch : ex->graph.chains) {
            if (ch.input->type == NodeType::InputVideo && chain_wants_alpha(ch, ex->video)) {
                ex->import_alpha = true;
                break;
            }
        }
    }
    std::vector<int> chain_rt_index(ex->graph.chains.size(), -1);
    for (size_t i = 0; i < ex->graph.chains.size(); ++i) {
        const Chain& ch = ex->graph.chains[i];
        const bool is_video = ch.input->type == NodeType::InputVideo;
        size_t depth = 32;  // audio frames are small
        if (is_video && ex->has_video) {
            const AVPixelFormat fmt = ex->native_fmt != AV_PIX_FMT_NONE ? ex->native_fmt : host_av_format(ex->video.pixel_format, ex->import_alpha);
            depth = video_queue_depth(fmt, ex->video.width, ex->video.height);
        }
        auto rt = std::make_unique<ChainRt>(is_video, depth);
        if (is_video && ex->has_video) ctx->log.log(RK_LOG_DEBUG, "{}: up to {} host frames queued", ch.encoder->label, depth);
        rt->chain = &ch;
        if (rt->video) {
            if (!ex->has_video) {
                ctx->log.log(RK_LOG_INFO, "{}: host sends no video; stream skipped", ch.encoder->label);
                continue;
            }
        } else {
            const json& tracks = ch.input->data.value("tracks", json("mix"));
            int want = tracks.is_array() && !tracks.empty() ? int_or(tracks[0], -1) : -1;
            if (tracks.is_array() && tracks.size() > 1)
                ctx->log.log(RK_LOG_WARN, "{}: mixing several host tracks into one input is not supported yet; using track {}", ch.input->label, want);
            for (size_t a = 0; a < ex->audio_in.size(); ++a)
                if (ex->audio_in[a].info.track_index == want) rt->host_audio = (int)a;
            if (rt->host_audio < 0 && want == -1 && !ex->audio_in.empty()) rt->host_audio = 0;
            if (rt->host_audio < 0) {
                ctx->log.log(RK_LOG_INFO, "{}: host track {} not provided (disabled?); stream skipped", ch.input->label, want);
                continue;
            }
        }
        chain_rt_index[i] = (int)ex->chains.size();
        ex->chains.push_back(std::move(rt));
    }

    // ---- muxer targets (needed before opening encoders: global-header flag) ----
    TokenContext tc;
    tc.host_path = ex->host_path;
    tc.scene = ex->scene.name;
    tc.ext = scene_primary_extension(ex->scene);
    if (ex->has_video) {
        tc.width = ex->video.width;
        tc.height = ex->video.height;
        tc.fps = (double)ex->video.fps_num / ex->video.fps_den;
    }
    ex->tokens = tc;
    // In file names the scene name is one path component: "Clips/Final" must not point
    // into a folder "Clips" (which usually doesn't exist, so the export failed).
    TokenContext file_tc = tc;
    file_tc.scene = sanitize_component(tc.scene);
    std::vector<std::filesystem::path> used_paths;
    for (auto& rm : ex->graph.muxers) {
        std::vector<std::pair<int, size_t>> streams;  // (pin, rt chain)
        for (auto& in : rm.inputs)
            if (chain_rt_index[in.chain] >= 0) streams.emplace_back(in.pin, (size_t)chain_rt_index[in.chain]);
        if (streams.empty()) {
            ctx->log.log(RK_LOG_WARN, "{}: no streams left after mapping host tracks; skipped", rm.muxer->label);
            continue;
        }
        for (auto* o : rm.outputs) {
            auto t = std::make_unique<MuxTarget>();
            t->muxer = rm.muxer;
            t->output = o;
            const bool discard = ex->pass == 1;  // the analysis pass of a two-pass encode writes nothing
            if (o->type == NodeType::OutputFile || discard) {
                if ((ex->flags & RK_EXPORT_NULL_OUTPUT) || discard) {
                    t->url = "NUL";
                    t->is_file = false;
                } else {
                    t->url = sanitize_filename(expand_tokens(o->str("filename", "{host_path}"), file_tc));
                    if (t->url.empty()) {
                        ex->fail(o->label + ": no output path (the host gave none and the node has no filename).");
                        break;
                    }
                    const auto path = output_path(t->url);
                    if (!input_path.empty() && same_file(path, output_path(input_path))) {
                        ex->fail(o->label + ": this output would overwrite the input file '" + input_path + "'. Choose another output name.");
                        break;
                    }
                    if (std::any_of(used_paths.begin(), used_paths.end(), [&](const auto& other) { return same_file(other, path); })) {
                        ex->fail(o->label + ": two outputs would write the same file '" + t->url + "'. Use a filename token to tell them apart.");
                        break;
                    }
                    used_paths.push_back(path);
                }
            } else {
                t->url = o->str("url");
                t->is_file = false;
                t->fail_on_error = o->data.value("failExportOnError", false);
                t->realtime = network_realtime(*o);
            }
            const char* fmt = ((ex->flags & RK_EXPORT_NULL_OUTPUT) && o->type == NodeType::OutputFile) || discard ? "null" : nullptr;
            std::string mf = rm.muxer->str("format");
            int r = avformat_alloc_output_context2(&t->oc, nullptr, fmt ? fmt : mf.c_str(), t->url.c_str());
            if (r < 0 || !t->oc) {
                ex->fail("Cannot create muxer '" + mf + "': " + av_err(r));
                break;
            }
            t->ex = ex.get();
            t->oc->interrupt_callback = {io_interrupt, t.get()};
            for (auto& [pin, ci] : streams) {
                AVStream* st = checked(avformat_new_stream(t->oc, nullptr));
                ex->chains[ci]->outs.emplace_back(t.get(), st->index);
            }
            ex->targets.push_back(std::move(t));
        }
        if (ex->failed) break;
    }
    if (ex->failed || ex->chains.empty() || ex->targets.empty()) {
        if (!ex->failed) ex->fail("Nothing to export: no stream of the scene matches what the host provides.");
        ex->error_out = ex->error;
        close_targets(ex.get(), false);
        *out = ex.release();
        return RK_E_SCENE_INVALID;
    }

    // ---- filter graphs + encoders (each encoder opens on its chain's worker) ----
    // A size target subtracts the audio's real rate, so audio encoders open first. Stream
    // indices in the files were assigned above; ex->chains keeps its order.
    std::vector<ChainRt*> open_order;
    for (auto& c : ex->chains) open_order.push_back(c.get());
    if (std::any_of(open_order.begin(), open_order.end(), [](const ChainRt* c) { return c->video && size_target_mb(*c->chain->encoder) > 0; }))
        std::stable_partition(open_order.begin(), open_order.end(), [](const ChainRt* c) { return !c->video; });
    for (ChainRt* c : open_order)
        if (!build_chain(ex.get(), *c) || !start_worker(ex.get(), *c)) {
            join_workers(ex.get());
            close_targets(ex.get(), false);
            *out = ex.release();
            return RK_E_ENCODER_UNAVAILABLE;
        }

    // ---- stream parameters, headers ----
    PhaseScope ps_open(RK_PHASE_OPEN);
    for (auto& c : ex->chains) {
        for (auto& [t, idx] : c->outs) {
            AVStream* st = t->oc->streams[idx];
            avcodec_parameters_from_context(st->codecpar, c->enc.get());
            st->time_base = c->enc->time_base;
            if (c->video) {
                st->avg_frame_rate = c->enc->framerate;
                st->sample_aspect_ratio = c->enc->sample_aspect_ratio;
                add_stream_side_data(st, c->enc.get(), *c->chain->encoder);
            } else {
                const Node& in = *c->chain->input;
                if (!in.str("language").empty()) av_dict_set(&st->metadata, "language", in.str("language").c_str(), 0);
                if (!in.str("title").empty()) av_dict_set(&st->metadata, "title", in.str("title").c_str(), 0);
            }
        }
    }
    for (auto& t : ex->targets) {
        const Node& mn = *t->muxer;
        // Default disposition on the first stream of each type.
        bool seen_v = false, seen_a = false;
        for (unsigned i = 0; i < t->oc->nb_streams; ++i) {
            AVStream* st = t->oc->streams[i];
            bool& seen = st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO ? seen_v : seen_a;
            if (!seen) st->disposition |= AV_DISPOSITION_DEFAULT;
            seen = true;
        }
        if (mn.data.contains("metadata") && mn.data["metadata"].is_object())
            for (auto& [k, v] : mn.data["metadata"].items())
                if (v.is_string()) av_dict_set(&t->oc->metadata, k.c_str(), v.get<std::string>().c_str(), 0);
        if (mn.str("chapters", "markers") != "none") {
            for (size_t i = 0; i < ex->chapters.size(); ++i) {
                auto* ch = checked((AVChapter*)av_mallocz(sizeof(AVChapter)));
                ch->id = (int64_t)i + 1;
                ch->time_base = {1, 1000000};
                ch->start = ex->chapters[i].start_us;
                ch->end = ex->chapters[i].end_us > ex->chapters[i].start_us ? ex->chapters[i].end_us : ex->chapters[i].start_us;
                av_dict_set(&ch->metadata, "title", ex->chapter_titles[i].c_str(), 0);
                av_dynarray_add(&t->oc->chapters, (int*)&t->oc->nb_chapters, ch);
            }
        }
        if (mn.str("format") == "matroska" && mn.data.contains("attachments")) {
            for (auto& a : mn.data["attachments"]) {
                std::string path = a.value("path", "");
                if (!is_destination_trusted(ctx->store_dir, "attachment", path)) {
                    ctx->log.log(RK_LOG_WARN, "attachment '{}' not approved on this PC; left out (approve it in Reflekt Studio)", path);
                    continue;
                }
                auto bytes = read_text_file(widen(path));
                if (!bytes) {
                    ctx->log.log(RK_LOG_WARN, "attachment '{}' not readable; skipped", path);
                    continue;
                }
                AVStream* st = checked(avformat_new_stream(t->oc, nullptr));
                st->codecpar->codec_type = AVMEDIA_TYPE_ATTACHMENT;
                st->codecpar->codec_id = AV_CODEC_ID_BIN_DATA;
                st->codecpar->extradata = checked((uint8_t*)av_mallocz(bytes->size() + AV_INPUT_BUFFER_PADDING_SIZE));
                memcpy(st->codecpar->extradata, bytes->data(), bytes->size());
                st->codecpar->extradata_size = (int)bytes->size();
                auto fname = std::filesystem::path(widen(path)).filename().wstring();
                av_dict_set(&st->metadata, "filename", narrow(fname).c_str(), 0);
                av_dict_set(&st->metadata, "mimetype", a.value("mimeType", "application/octet-stream").c_str(), 0);
            }
        }

        if (!(t->oc->oformat->flags & AVFMT_NOFILE)) {
            AVDictionary* popts = nullptr;
            if (t->output->type == NodeType::OutputNetwork) {
                popts = dict_from(t->output->data.value("protocolOptions", json::object()));
                // A dead server must not hang the export: give up on a stalled read/write
                // after 10 s unless the scene sets its own timeout.
                if (!av_dict_get(popts, "rw_timeout", nullptr, 0) && !av_dict_get(popts, "timeout", nullptr, 0))
                    av_dict_set(&popts, "rw_timeout", "10000000", 0);
                // SRT in live mode drops what it hasn't sent yet when the socket closes, and
                // the encoders hand over their last second or so all at once at the end: the
                // stream's ending was cut off. Wait up to 5 s for it unless the scene says.
                const char* proto = avio_find_protocol_name(t->url.c_str());
                if (proto && strcmp(proto, "srt") == 0 && !av_dict_get(popts, "linger", nullptr, 0))
                    av_dict_set(&popts, "linger", "5", 0);
            }
            std::string io = t->url;
            if (t->is_file) {
                std::error_code ec;
                if (!stage_output(*t, io, ec)) {
                    ex->fail("Cannot prepare output " + t->url + ": " + ec.message());
                    av_dict_free(&popts);
                    break;
                }
                // MP4 fast-start reopens AVFormatContext::url during the trailer, so it must
                // also see the staging file, not the previous destination.
                char* url = av_strdup(io.c_str());
                if (!url) { av_dict_free(&popts); throw std::bad_alloc(); }
                av_freep(&t->oc->url);
                t->oc->url = url;
            }
            int r = avio_open2(&t->oc->pb, io.c_str(), AVIO_FLAG_WRITE, &t->oc->interrupt_callback, &popts);
            av_dict_free(&popts);
            if (r < 0) {
                if (t->fail_on_error) {
                    ex->fail("Cannot open output " + t->url + ": " + av_err(r));
                    break;
                }
                t->dead = true;
                ctx->log.log(RK_LOG_WARN, "cannot open {} ({}); continuing without it", t->url, av_err(r));
                continue;
            }
            t->created_file = t->is_file;
        }
        // Scene Test's null muxer must not receive the real container's options.
        bool null_target = strcmp(t->oc->oformat->name, "null") == 0 && mn.str("format") != "null";
        AVDictionary* mopts = null_target ? nullptr : dict_from(mn.data.value("options", json::object()));
        int r = avformat_write_header(t->oc, &mopts);
        if (mopts) {
            ctx->log.log(RK_LOG_WARN, "{}: muxer options not recognised: {}", mn.label, leftover(mopts));
            av_dict_free(&mopts);
        }
        if (r < 0) {
            if (t->fail_on_error) {
                ex->fail("Cannot start " + mn.str("format") + " output " + t->url + ": " + av_err(r));
                break;
            }
            t->dead = true;
            continue;
        }
        t->header_written = true;
        ctx->log.log(RK_LOG_INFO, "output {} ({}, {} streams)", t->url, t->oc->oformat->name, t->oc->nb_streams);
        if (t->output->type == NodeType::OutputNetwork && ex->pass != 1) {
            // ~10 s of packets at 60 fps with audio; beyond that a non-fatal output is dropped.
            // A real-time output keeps its queue full, and the export can't finish until the
            // queue is sent: ~2 s of packets is enough to smooth out the encoders.
            t->packets = std::make_unique<BoundedQueue<PacketPtr>>(t->realtime ? 256 : 1500);
            if (t->realtime) ctx->log.log(RK_LOG_INFO, "output {} sends at real-time pace", t->url);
            t->writer = std::thread(network_writer, ex.get(), t.get());
        }
    }
    if (ex->failed) {
        join_workers(ex.get());
        close_targets(ex.get(), false);
        delete_partial_files(ex.get());
        *out = ex.release();
        return RK_E_IO;
    }

    // Every video chain takes the fast VUYA path: convert in the push call, straight from
    // the host's buffer, instead of copying the 8 MB frame first and converting the copy.
    ex->direct_vuya = ex->has_video;
    for (auto& c : ex->chains)
        if (c->video && !c->fast_vuya) ex->direct_vuya = false;

    ex->started = true;
    ex->t_start = std::chrono::steady_clock::now();
    *out = ex.release();
    return RK_OK;
}

}  // namespace

rk_result export_begin(rk_context* ctx, const rk_export_desc* d, rk_export** out, AVPixelFormat native_fmt, int pass,
                       const std::string& pass_dir, AVBufferRef* decode_device, double size_scale, const std::string& input_path) {
    PhaseScope ps(RK_PHASE_PRE_INIT);
    if (!d || !d->scene || !out) return RK_E_INVALID_ARG;
    auto ex = std::make_unique<rk_export>();
    ex->ctx = ctx;
    ex->native_fmt = native_fmt;
    ex->pass = pass;
    ex->pass_dir = pass_dir;
    ex->size_scale = size_scale;
    ex->decode_device = decode_device;
    try {
        return begin_export(ctx, d, ex, out, input_path);
    } catch (const std::exception& e) {
        // A scene value of the wrong type (say "bitrate": 8000000 instead of "8M") throws from
        // the JSON library, possibly after some encoder workers started. Stop them before the
        // handle goes: destroying a running std::thread would end the host process.
        if (!ex) throw;
        const bool scene_value = dynamic_cast<const json::exception*>(&e) != nullptr;
        const bool no_memory = dynamic_cast<const std::bad_alloc*>(&e) != nullptr;
        ex->fail(scene_value ? std::string("The scene has a setting of the wrong type: ") + e.what()
                 : no_memory ? std::string("Out of memory starting the export.")
                             : std::string("The export could not start: ") + e.what());
        join_workers(ex.get());
        close_targets(ex.get(), false);
        delete_partial_files(ex.get());
        *out = ex.release();
        return scene_value ? RK_E_SCENE_INVALID : no_memory ? RK_E_OUT_OF_MEMORY : RK_E_INTERNAL;
    }
}

rk_result export_push_video(rk_export* ex, const rk_video_frame* fr) {
    if (ex->cancelled) return RK_E_CANCELLED;
    if (ex->failed || !ex->started) return RK_E_INTERNAL;
    if (!ex->has_video || !fr) return RK_E_INVALID_ARG;
    const auto t0 = Clock::now();
    ex->frames_pushed++;
    if (ex->direct_vuya) {
        const rk_stream_info& v = ex->video;
        if (!fr->planes[0] || std::abs((int64_t)fr->strides[0]) < 4LL * v.width) {
            if (fr->flags & RK_FRAME_KEEP_REFERENCE && fr->release) fr->release(fr->release_user, fr);
            ex->fail("Bad video frame: missing plane or stride too small");
            return RK_E_INVALID_ARG;
        }
        FramePtr host = make_frame();  // a header over the host's memory, nothing allocated
        FramePtr f = make_frame();
        if (!host || !f) {
            if (fr->flags & RK_FRAME_KEEP_REFERENCE && fr->release) fr->release(fr->release_user, fr);
            ex->fail("Out of memory converting a video frame.");
            return RK_E_OUT_OF_MEMORY;
        }
        host->format = AV_PIX_FMT_VUYA;
        host->width = v.width;
        host->height = v.height;
        host->data[0] = const_cast<uint8_t*>(fr->planes[0]);
        host->linesize[0] = fr->strides[0];  // negative for bottom-up: rows are still found by y * stride
        f->format = AV_PIX_FMT_YUV420P;
        f->width = v.width;
        f->height = v.height;
        const bool ok = ex->frame_pool.get_buffer(f.get());
        if (ok) {
            if (!ex->vuya) ex->vuya = std::make_unique<Vuya420Converter>(vuya_threads());
            ex->vuya->convert(host.get(), f.get());
        }
        f->pts = fr->pts;  // the release callback may recycle the frame descriptor too
        if (fr->flags & RK_FRAME_KEEP_REFERENCE && fr->release) fr->release(fr->release_user, fr);
        if (!ok) {
            ex->fail("Out of memory converting a video frame.");
            return RK_E_INTERNAL;
        }
        f->sample_aspect_ratio = {v.par_num > 0 ? v.par_num : 1, v.par_den > 0 ? v.par_den : 1};
        ex->push_import_ms += ms_since(t0);
        return export_push_frame(ex, std::move(f));
    }
    std::string err;
    FramePtr f = import_video_frame(ex->video, *fr, err, &ex->frame_pool, ex->import_alpha, ex->import_clamp_float);
    if (fr->flags & RK_FRAME_KEEP_REFERENCE && fr->release) fr->release(fr->release_user, fr);
    ex->push_import_ms += ms_since(t0);
    if (!f) {
        ex->fail("Bad video frame: " + err);
        return RK_E_INVALID_ARG;
    }
    if (ex->video.field_order != RK_FIELD_PROGRESSIVE) {
        f->flags |= AV_FRAME_FLAG_INTERLACED;
        if (ex->video.field_order == RK_FIELD_TFF) f->flags |= AV_FRAME_FLAG_TOP_FIELD_FIRST;
    }
    return export_push_frame(ex, std::move(f));
}

rk_result export_push_frame(rk_export* ex, FramePtr f) {
    if (ex->cancelled) return RK_E_CANCELLED;
    if (ex->failed || !ex->started) return RK_E_INTERNAL;
    int last_video = -1;
    for (int i = (int)ex->chains.size() - 1; i >= 0; --i) {
        if (ex->chains[i]->video) {
            last_video = i;
            break;
        }
    }
    for (int i = 0; i < (int)ex->chains.size(); ++i) {
        auto& c = ex->chains[i];
        if (!c->video) continue;
        // Move the caller's frame into the last (typically only) chain instead of cloning + unreffing it.
        FramePtr ref = (i == last_video) ? std::move(f) : FramePtr(av_frame_clone(f.get()));
        if (!ref) {
            ex->fail("Out of memory queueing a video frame.");
            return RK_E_OUT_OF_MEMORY;
        }
        ref->color_range = c->src_range;
        ref->colorspace = c->src_space;
        ref->color_primaries = c->src_prim;
        ref->color_trc = c->src_trc;
        const auto t0 = Clock::now();
        const bool pushed = c->queue.push(std::move(ref));
        c->push_wait_ms += ms_since(t0);
        if (!pushed) return ex->cancelled ? RK_E_CANCELLED : RK_E_INTERNAL;
    }
    return RK_OK;
}

rk_result export_push_audio_frame(rk_export* ex, uint32_t idx, FramePtr f) {
    if (ex->cancelled) return RK_E_CANCELLED;
    if (ex->failed || !ex->started) return RK_E_INTERNAL;
    if (idx >= ex->audio_in.size() || !f || f->nb_samples <= 0) return RK_E_INVALID_ARG;
    AudioIn& ai = ex->audio_in[idx];
    f->pts = ai.next_pts;
    ai.next_pts += f->nb_samples;
    int last_audio = -1;
    for (int i = (int)ex->chains.size() - 1; i >= 0; --i) {
        if (!ex->chains[i]->video && ex->chains[i]->host_audio == (int)idx) {
            last_audio = i;
            break;
        }
    }
    for (int i = 0; i < (int)ex->chains.size(); ++i) {
        auto& c = ex->chains[i];
        if (c->video || c->host_audio != (int)idx) continue;
        // Move into the last (usually only) chain to skip an AVFrame alloc/unref per audio chunk.
        FramePtr ref = (i == last_audio) ? std::move(f) : FramePtr(av_frame_clone(f.get()));
        if (!ref) {
            ex->fail("Out of memory queueing audio.");
            return RK_E_OUT_OF_MEMORY;
        }
        if (av_channel_layout_compare(&ref->ch_layout, &c->src_layout) != 0) {
            av_channel_layout_uninit(&ref->ch_layout);
            av_channel_layout_copy(&ref->ch_layout, &c->src_layout);
        }
        if (!c->queue.push(std::move(ref))) return ex->cancelled ? RK_E_CANCELLED : RK_E_INTERNAL;
    }
    return RK_OK;
}

rk_result export_push_audio(rk_export* ex, uint32_t idx, const float* const* planes, int32_t n) {
    if (ex->cancelled) return RK_E_CANCELLED;
    if (ex->failed || !ex->started) return RK_E_INTERNAL;
    if (idx >= ex->audio_in.size() || !planes || n <= 0) return RK_E_INVALID_ARG;
    AudioIn& ai = ex->audio_in[idx];
    const int count = ai.info.planar_float ? ai.info.channels : 1;
    for (int i = 0; i < count; ++i) {
        if (!planes[i]) {
            ex->fail(std::format("Bad audio input {}: missing sample plane {}.", idx, i));
            return RK_E_INVALID_ARG;
        }
    }
    FramePtr f = import_audio_frame(ai.layout, ai.info.sample_rate, planes, ai.info.planar_float, n, ai.next_pts);
    if (!f) return RK_E_OUT_OF_MEMORY;
    return export_push_audio_frame(ex, idx, std::move(f));
}

// After a successful export: compares each file that has a size target with that target and
// records the largest ratio in ex->size_over. The rate ceiling should keep every file under;
// an encoder that breaks its own buffer limit is reported here (Transcode then redoes it).
void check_size_targets(rk_export* ex) {
    ex->size_over = 0;
    if (ex->pass == 1 || (ex->flags & RK_EXPORT_NULL_OUTPUT) || ex->video.total_frames <= 0) return;
    for (auto& t : ex->targets) {
        if (!t->created_file) continue;
        double limit = 0;
        for (auto& c : ex->chains)
            for (auto& [t2, idx] : c->outs)
                if (t2 == t.get() && c->video)
                    if (const double m = size_target_mb(*c->chain->encoder); m > 0) limit = limit > 0 ? std::min(limit, m) : m;
        if (limit <= 0) continue;
        const int64_t bytes = t->final_bytes;
        const double ratio = (double)bytes / (limit * 1e6);
        ex->size_over = std::max(ex->size_over, ratio);
        if (ratio > 1)
            ex->ctx->log.log(RK_LOG_WARN, "{} is {:.2f} MB, over its {} MB size target", t->url, bytes / 1e6, limit);
        else
            ex->ctx->log.log(RK_LOG_INFO, "{} is {:.2f} MB ({:.0f} % of its {} MB size target)", t->url, bytes / 1e6, ratio * 100, limit);
    }
}

rk_result export_finish(rk_export* ex) {
    if (ex->finished) return ex->success ? RK_OK : RK_E_INTERNAL;
    ex->finished = true;
    if (!ex->started) return RK_E_INTERNAL;  // a handle from a failed export_begin: nothing was exported
    {
        PhaseScope ps(RK_PHASE_PRE_CLOSE);
        join_workers(ex);
    }
    bool ok = !ex->failed && !ex->cancelled;
    close_targets(ex, ok);
    ok = ok && !ex->failed && !ex->cancelled;
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - ex->t_start).count();
    int64_t frames = 0;
    for (auto& c : ex->chains)
        if (c->video) { frames = c->frames_out; break; }
    const double fps = secs > 0 ? frames / secs : 0;
    ex->final_fps = fps;
    if (!ok) {
        delete_partial_files(ex);
        ex->ctx->log.log(ex->cancelled ? RK_LOG_INFO : RK_LOG_ERROR, "export {}", ex->cancelled ? "cancelled" : "failed");
        return ex->cancelled ? RK_E_CANCELLED : RK_E_IO;
    }
    check_size_targets(ex);
    if (ex->size_over > 1) {
        // Discard this attempt now: a retry might fail before opening its files, or
        // filename tokens might expand differently. Never post-process a failed attempt.
        delete_partial_files(ex);
        if (ex->redo_if_oversize) return RK_OK;  // the caller consumes size_over and starts a new pass
        ex->fail(std::format("The file reached {:.1f} % of its size target. Raise the limit or export a shorter clip.", ex->size_over * 100));
        return RK_E_IO;
    }
    {
        const std::lock_guard lk(ex->publish_mu);
        if (ex->cancelled) {
            delete_partial_files(ex);
            return RK_E_CANCELLED;
        }
        ex->publishing = true;  // a cancel after this point cannot roll back publication
    }
    if (!publish_outputs(ex)) {
        delete_partial_files(ex);
        return RK_E_IO;
    }
    ex->success = true;
    {
        PhaseScope ps(RK_PHASE_CLOSE);
        ex->ctx->log.log(RK_LOG_INFO, "done: {} video frames in {:.2f} s ({:.1f} fps)", frames, secs, fps);
        for (auto& c : ex->chains) {
            if (!c->video || c->frames_out == 0) continue;
            const double n = (double)c->frames_out, pushed = ex->frames_pushed > 0 ? (double)ex->frames_pushed : n;
            ex->ctx->log.log(RK_LOG_INFO,
                             "video timing per frame ({}): host push {:.2f} ms copy + {:.2f} ms waiting for queue room; "
                             "filter {:.2f} ms + {:.2f} ms waiting for the encoder; encoder {:.2f} ms",
                             c->chain->encoder->id, ex->push_import_ms / pushed, c->push_wait_ms / pushed, c->filter_ms / n,
                             c->filter_wait_ms / n, c->encode_ms / n);
        }
        std::string cpu;
        for (auto& c : ex->chains) {
            cpu += std::format("{}{} {:.1f} s", cpu.empty() ? "" : "; ", c->chain->encoder->id, c->worker_cpu_ms / 1000);
            if (c->video) cpu += std::format(" + filter {:.1f} s", c->filter_cpu_ms / 1000);
        }
        ex->ctx->log.log(RK_LOG_INFO, "CPU time in Reflekt's threads (encoder + filter thread per chain; the host's own thread not included): {}", cpu);
        run_postprocessing(ex, frames);
    }
    return RK_OK;
}

void export_cancel(rk_export* ex) {
    const std::lock_guard lk(ex->publish_mu);
    if (ex->publishing) return;
    ex->cancelled = true;
    for (auto& c : ex->chains) c->queue.close();
}

void export_progress(rk_export* ex, rk_progress* p) {
    int64_t frames = 0;
    for (auto& c : ex->chains)
        if (c->video) { frames = c->frames_out; break; }
    p->frames_encoded = frames;
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - ex->t_start).count();
    const double final_fps = ex->final_fps;  // 0 until export_finish has measured it
    p->encode_fps = ex->finished && final_fps > 0 ? final_fps : (secs > 0 ? frames / secs : 0);
    int64_t bytes = 0;
    for (auto& t : ex->targets) {
        std::lock_guard lk(t->mu);
        bytes += t->oc && t->oc->pb ? std::max<int64_t>(0, avio_tell(t->oc->pb)) : t->final_bytes;
    }
    p->bytes_written = bytes;
    p->phase = ex->finished ? RK_PHASE_CLOSE : ex->started ? RK_PHASE_ENCODE : RK_PHASE_OPEN;
}

void export_destroy(rk_export* ex) {
    if (!ex) return;
    if (ex->started && !ex->finished) {
        export_cancel(ex);
        join_workers(ex);
        close_targets(ex, false);
        delete_partial_files(ex);
    } else {
        close_targets(ex, false);
    }
    delete ex;
}

}  // namespace rk
