// Capability discovery: encoders/filters/muxers with their AVOptions, live
// hardware-encoder probing, and the system-info header for logs.
#include "context.h"
#include "util.h"

#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#include <fstream>
#endif

#include <chrono>
#include <cstring>
#include <thread>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
}

namespace rk {

namespace {

const char* opt_type_name(AVOptionType t) {
    switch (t) {
        case AV_OPT_TYPE_FLAGS: return "flags";
        case AV_OPT_TYPE_INT: return "int";
        case AV_OPT_TYPE_INT64: return "int64";
        case AV_OPT_TYPE_UINT: return "uint";
        case AV_OPT_TYPE_UINT64: return "uint64";
        case AV_OPT_TYPE_DOUBLE: return "double";
        case AV_OPT_TYPE_FLOAT: return "float";
        case AV_OPT_TYPE_STRING: return "string";
        case AV_OPT_TYPE_RATIONAL: return "rational";
        case AV_OPT_TYPE_BINARY: return "binary";
        case AV_OPT_TYPE_DICT: return "dict";
        case AV_OPT_TYPE_IMAGE_SIZE: return "image_size";
        case AV_OPT_TYPE_PIXEL_FMT: return "pixel_fmt";
        case AV_OPT_TYPE_SAMPLE_FMT: return "sample_fmt";
        case AV_OPT_TYPE_VIDEO_RATE: return "video_rate";
        case AV_OPT_TYPE_DURATION: return "duration";
        case AV_OPT_TYPE_COLOR: return "color";
        case AV_OPT_TYPE_BOOL: return "bool";
        case AV_OPT_TYPE_CHLAYOUT: return "channel_layout";
        default: return "other";
    }
}

json options_json(const AVClass* cls) {
    json out = json::array();
    if (!cls) return out;
    std::map<std::string, json> choices;
    const AVOption* o = nullptr;
    while ((o = av_opt_next(&cls, o))) {
        if (o->flags & AV_OPT_FLAG_DEPRECATED) continue;
        if (o->type == AV_OPT_TYPE_CONST) {
            if (o->unit) choices[o->unit].push_back({{"name", o->name}, {"help", o->help ? o->help : ""}, {"value", o->default_val.i64}});
            continue;
        }
        json j = {{"name", o->name}, {"help", o->help ? o->help : ""}, {"type", opt_type_name(o->type)}};
        switch (o->type) {
            case AV_OPT_TYPE_INT: case AV_OPT_TYPE_INT64: case AV_OPT_TYPE_UINT: case AV_OPT_TYPE_UINT64:
            case AV_OPT_TYPE_FLAGS: case AV_OPT_TYPE_BOOL: case AV_OPT_TYPE_DURATION:
            case AV_OPT_TYPE_PIXEL_FMT: case AV_OPT_TYPE_SAMPLE_FMT:
                j["default"] = o->default_val.i64; break;
            case AV_OPT_TYPE_DOUBLE: case AV_OPT_TYPE_FLOAT: case AV_OPT_TYPE_RATIONAL:
                j["default"] = o->default_val.dbl; break;
            case AV_OPT_TYPE_STRING: case AV_OPT_TYPE_IMAGE_SIZE: case AV_OPT_TYPE_VIDEO_RATE:
            case AV_OPT_TYPE_COLOR: case AV_OPT_TYPE_CHLAYOUT:
                j["default"] = o->default_val.str ? o->default_val.str : ""; break;
            default: break;
        }
        if (o->type != AV_OPT_TYPE_STRING) {
            j["min"] = o->min;
            j["max"] = o->max;
        }
        if (o->unit) j["unit"] = o->unit;
        out.push_back(std::move(j));
    }
    for (auto& j : out)
        if (j.contains("unit") && choices.count(j["unit"].get<std::string>())) j["choices"] = choices[j["unit"].get<std::string>()];
    return out;
}

template <class T>
std::vector<T> supported(const AVCodec* c, AVCodecConfig cfg) {
    const void* p = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(nullptr, c, cfg, 0, &p, &n) < 0 || !p) return {};
    auto* arr = static_cast<const T*>(p);
    return std::vector<T>(arr, arr + n);
}

AVPixelFormat probe_pix_fmt(const AVCodec* c) {
    auto fmts = supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT);
    for (AVPixelFormat want : {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P, AV_PIX_FMT_P010LE, AV_PIX_FMT_BGRA})
        for (auto f : fmts)
            if (f == want) return f;
    for (auto f : fmts) {
        auto* d = av_pix_fmt_desc_get(f);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return f;
    }
    return AV_PIX_FMT_NONE;
}

// Last non-empty FFmpeg log line, without the "[encoder @ 0x...] " prefix.
std::string last_line(const std::string& s) {
    std::string best;
    size_t start = 0;
    while (start < s.size()) {
        size_t end = s.find('\n', start);
        if (end == std::string::npos) end = s.size();
        std::string line = s.substr(start, end - start);
        if (!line.empty()) best = line;
        start = end + 1;
    }
    if (best.starts_with("[")) {
        size_t close = best.find("] ");
        if (close != std::string::npos) best = best.substr(close + 2);
    }
    return best;
}

bool feed_and_count(AVCodecContext* cc, AVFrame* f, int& packets) {
    int r = avcodec_send_frame(cc, f);
    if (r >= 0) r = avcodec_send_frame(cc, nullptr);
    auto pkt = make_packet();
    while (r >= 0) {
        r = avcodec_receive_packet(cc, pkt.get());
        if (r >= 0) {
            ++packets;
            av_packet_unref(pkt.get());
        }
    }
    return r == AVERROR_EOF;
}

}  // namespace

bool is_hw_encoder_name(const std::string& n) {
    for (const char* suf : {"_nvenc", "_amf", "_qsv", "_mf", "_vaapi", "_vulkan", "_d3d12va", "_videotoolbox"})
        if (n.size() > strlen(suf) && n.compare(n.size() - strlen(suf), strlen(suf), suf) == 0) return true;
    return false;
}

// A size limit ("fit in N MB") works by setting the bitrate, so it needs an encoder that keeps
// to one. Lossless codecs don't, nor do the intermediate codecs whose rate comes from their
// profile (ProRes, DNxHD/HR, CineForm, HAP), DV with its fixed rate, or the image codecs set by
// quality (JPEG 2000, JPEG-LS, WebP, OpenEXR).
bool can_aim_at_bitrate(const AVCodec* c) {
    if (!c || c->type != AVMEDIA_TYPE_VIDEO) return false;
    switch (c->id) {
    case AV_CODEC_ID_PRORES: case AV_CODEC_ID_DNXHD: case AV_CODEC_ID_CFHD: case AV_CODEC_ID_HAP: case AV_CODEC_ID_DVVIDEO:
    case AV_CODEC_ID_JPEG2000: case AV_CODEC_ID_JPEGLS: case AV_CODEC_ID_WEBP: case AV_CODEC_ID_EXR:
        return false;
    default:
        break;
    }
    const AVCodecDescriptor* d = avcodec_descriptor_get(c->id);
    return !(d && (d->props & AV_CODEC_PROP_LOSSLESS) && !(d->props & AV_CODEC_PROP_LOSSY));
}

namespace {

bool is_unsupported_gpu_encoder(const std::string& name) {
    return name.ends_with("_vulkan") || name.ends_with("_vaapi") || name.ends_with("_d3d12va");
}

std::string hw_family(const std::string& name) {
    for (const char* suf : {"_nvenc", "_amf", "_qsv", "_mf"})
        if (name.ends_with(suf)) return suf;
    return "other";
}

rk_context::HwProbe probe_hw_encoder_here(rk_context* ctx, const std::string& name) {
    rk_context::HwProbe res;
    const AVCodec* c = avcodec_find_encoder_by_name(name.c_str());
    auto t0 = std::chrono::steady_clock::now();
    if (!c) {
        res.reason = "not present in this FFmpeg build";
    } else if (is_unsupported_gpu_encoder(name)) {
        res.reason = "needs GPU-side frames; not supported by Reflekt yet";
    } else {
        FfmpegCapture cap;
        CodecCtxPtr cc(checked(avcodec_alloc_context3(c)));
        const bool video = c->type == AVMEDIA_TYPE_VIDEO;
        int r = 0;
        if (video) {
            cc->width = 640;
            cc->height = 360;
            cc->time_base = {1, 30};
            cc->framerate = {30, 1};
            cc->pix_fmt = probe_pix_fmt(c);
            r = cc->pix_fmt == AV_PIX_FMT_NONE ? AVERROR(EINVAL) : avcodec_open2(cc.get(), c, nullptr);
        } else {
            auto fmts = supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT);
            cc->sample_fmt = fmts.empty() ? AV_SAMPLE_FMT_FLTP : fmts.front();
            cc->sample_rate = 48000;
            cc->time_base = {1, 48000};
            av_channel_layout_default(&cc->ch_layout, 2);
            cc->bit_rate = 128000;
            r = avcodec_open2(cc.get(), c, nullptr);
        }
        if (r < 0) {
            auto l = last_line(cap.text());
            res.reason = l.empty() ? av_err(r) : l;
        } else {
            FramePtr f(checked(av_frame_alloc()));
            f->pts = 0;
            if (video) {
                f->format = cc->pix_fmt;
                f->width = cc->width;
                f->height = cc->height;
                av_frame_get_buffer(f.get(), 0);
                for (int p = 0; p < 4 && f->data[p]; ++p)
                    memset(f->data[p], p == 0 ? 16 : 128, (size_t)f->linesize[p] * (p == 0 ? f->height : f->height / 2));
            } else {
                f->format = cc->sample_fmt;
                f->sample_rate = cc->sample_rate;
                f->nb_samples = cc->frame_size > 0 ? cc->frame_size : 1024;
                av_channel_layout_copy(&f->ch_layout, &cc->ch_layout);
                av_frame_get_buffer(f.get(), 0);
                av_samples_set_silence(f->extended_data, 0, f->nb_samples, f->ch_layout.nb_channels, (AVSampleFormat)f->format);
            }
            int packets = 0;
            feed_and_count(cc.get(), f.get(), packets);
            res.usable = packets > 0;
            if (!res.usable) {
                auto l = last_line(cap.text());
                res.reason = l.empty() ? "opened but produced no packets" : l;
            }
        }
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    ctx->log.log(RK_LOG_DEBUG, "HW probe {}: {} ({} ms){}", name, res.usable ? "usable" : "unavailable", ms,
                 res.reason.empty() ? "" : " - " + res.reason);
    return res;
}

}  // namespace

rk_context::HwProbe probe_hw_encoder(rk_context* ctx, const std::string& name) {
    {
        std::lock_guard lk(ctx->mu);
        if (auto it = ctx->hw_probe.find(name); it != ctx->hw_probe.end()) return it->second;
    }
    rk_context::HwProbe res;
    if (is_unsupported_gpu_encoder(name)) {
        res.reason = "needs GPU-side frames; not supported by Reflekt yet";
    } else {
        // Test-open on a throwaway thread. Hardware wrappers change per-thread state
        // on the thread that opens/closes them: FFmpeg's Media Foundation encoders
        // call CoUninitialize/MFShutdown on close, which tore down the host's COM
        // apartment (Reflekt Studio crashed in Qt's teardown). A fresh thread keeps
        // that away from the host's threads.
        std::thread([&] { res = probe_hw_encoder_here(ctx, name); }).join();
    }
    std::lock_guard lk(ctx->mu);
    ctx->hw_probe[name] = res;
    return res;
}

std::string capabilities_json(rk_context* ctx, bool force) {
    {
        std::lock_guard lk(ctx->mu);
        if (!force && !ctx->caps_json.empty()) return ctx->caps_json;
        if (force) ctx->hw_probe.clear();
    }

    // Probe independent HW driver families concurrently (serial within each family so COM/MF/AMF/QSV
    // and vendor DLL state stay single-threaded, while avoiding ~2s of serial cross-vendor waits).
    {
        std::map<std::string, std::vector<std::string>> buckets;
        std::vector<std::pair<std::string, rk_context::HwProbe>> immediate;
        void* it0 = nullptr;
        while (const AVCodec* c = av_codec_iterate(&it0)) {
            if (!av_codec_is_encoder(c)) continue;
            if (c->type != AVMEDIA_TYPE_VIDEO && c->type != AVMEDIA_TYPE_AUDIO) continue;
            if (!((c->capabilities & AV_CODEC_CAP_HARDWARE) != 0 || is_hw_encoder_name(c->name))) continue;
            bool cached = false;
            {
                std::lock_guard lk(ctx->mu);
                cached = ctx->hw_probe.find(c->name) != ctx->hw_probe.end();
            }
            if (cached) continue;
            if (is_unsupported_gpu_encoder(c->name)) {
                rk_context::HwProbe r;
                r.reason = "needs GPU-side frames; not supported by Reflekt yet";
                immediate.emplace_back(c->name, std::move(r));
            } else {
                buckets[hw_family(c->name)].emplace_back(c->name);
            }
        }
        std::vector<std::vector<std::pair<std::string, rk_context::HwProbe>>> results(buckets.size());
        std::vector<std::thread> workers;
        workers.reserve(buckets.size());
        size_t bi = 0;
        for (const auto& [fam, names] : buckets) {
            (void)fam;
            auto& out = results[bi++];
            workers.emplace_back([ctx, names, &out] {
                out.reserve(names.size());
                for (const auto& n : names) out.emplace_back(n, probe_hw_encoder_here(ctx, n));
            });
        }
        for (auto& t : workers) t.join();
        std::lock_guard lk(ctx->mu);
        for (auto& [n, r] : immediate) ctx->hw_probe[n] = std::move(r);
        for (auto& vec : results)
            for (auto& [n, r] : vec) ctx->hw_probe[n] = std::move(r);
    }

    json root;
    root["ffmpeg"] = {{"version", ctx->ffmpeg.version}, {"license", ctx->ffmpeg.license}, {"dir", ctx->ffmpeg.dir},
                      {"gpl", ctx->ffmpeg.gpl}, {"nonfree", ctx->ffmpeg.nonfree}};

    json encs = json::array();
    void* it = nullptr;
    while (const AVCodec* c = av_codec_iterate(&it)) {
        if (!av_codec_is_encoder(c)) continue;
        if (c->type != AVMEDIA_TYPE_VIDEO && c->type != AVMEDIA_TYPE_AUDIO) continue;
        json e = {{"name", c->name},
                  {"longName", c->long_name ? c->long_name : ""},
                  {"media", c->type == AVMEDIA_TYPE_VIDEO ? "video" : "audio"},
                  {"codec", avcodec_get_name(c->id)},
                  {"experimental", (c->capabilities & AV_CODEC_CAP_EXPERIMENTAL) != 0},
                  {"hardware", (c->capabilities & AV_CODEC_CAP_HARDWARE) != 0 || is_hw_encoder_name(c->name)},
                  {"sliceThreads", (c->capabilities & AV_CODEC_CAP_SLICE_THREADS) != 0},
                  {"frameThreads", (c->capabilities & AV_CODEC_CAP_FRAME_THREADS) != 0}};
        if (c->type == AVMEDIA_TYPE_VIDEO) {
            json pf = json::array();
            for (auto f : supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT))
                if (auto n = av_get_pix_fmt_name(f)) pf.push_back(n);
            e["pixelFormats"] = pf;
            e["sizeTarget"] = can_aim_at_bitrate(c);  // can take a size limit ("Fit in (MB)")
        } else {
            json sf = json::array(), sr = json::array(), cl = json::array();
            for (auto f : supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT))
                if (auto n = av_get_sample_fmt_name(f)) sf.push_back(n);
            for (auto r : supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE)) sr.push_back(r);
            for (auto& l : supported<AVChannelLayout>(c, AV_CODEC_CONFIG_CHANNEL_LAYOUT)) {
                char buf[128];
                if (av_channel_layout_describe(&l, buf, sizeof buf) > 0) cl.push_back(buf);
            }
            e["sampleFormats"] = sf;
            e["sampleRates"] = sr;
            e["channelLayouts"] = cl;
        }
        if (e["hardware"].get<bool>()) {
            auto p = probe_hw_encoder(ctx, c->name);
            e["usable"] = p.usable;
            if (!p.reason.empty()) e["reason"] = p.reason;
        } else {
            e["usable"] = true;
        }
        e["options"] = options_json(c->priv_class);
        encs.push_back(std::move(e));
    }
    root["encoders"] = encs;

    json filters = json::array();
    it = nullptr;
    while (const AVFilter* f = av_filter_iterate(&it)) {
        if (avfilter_filter_pad_count(f, 0) != 1 || avfilter_filter_pad_count(f, 1) != 1) continue;
        // Dynamic inputs/outputs are fine when the static pads are one in, one out:
        // FFmpeg 8's scale has an optional "ref" input and must still be offered.
        if (f->flags & AVFILTER_FLAG_HWDEVICE) continue;
        auto ti = avfilter_pad_get_type(f->inputs, 0), to = avfilter_pad_get_type(f->outputs, 0);
        if (ti != to || (ti != AVMEDIA_TYPE_VIDEO && ti != AVMEDIA_TYPE_AUDIO)) continue;
        if (strstr(f->name, "_cuda") || strstr(f->name, "_vulkan") || strstr(f->name, "_opencl") || strstr(f->name, "_qsv") ||
            strstr(f->name, "_d3d11") || strstr(f->name, "_d3d12") || strstr(f->name, "_vaapi") || strstr(f->name, "_npp") ||
            strcmp(f->name, "hwupload") == 0 || strcmp(f->name, "hwdownload") == 0 || strcmp(f->name, "hwmap") == 0)
            continue;  // GPU-side filters need hardware frames contexts
        filters.push_back({{"name", f->name},
                           {"description", f->description ? f->description : ""},
                           {"media", ti == AVMEDIA_TYPE_VIDEO ? "video" : "audio"},
                           {"options", options_json(f->priv_class)}});
    }
    root["filters"] = filters;

    json muxers = json::array();
    it = nullptr;
    while (const AVOutputFormat* m = av_muxer_iterate(&it)) {
        muxers.push_back({{"name", m->name},
                          {"longName", m->long_name ? m->long_name : ""},
                          {"extensions", m->extensions ? m->extensions : ""},
                          {"mimeType", m->mime_type ? m->mime_type : ""},
                          {"noFile", (m->flags & AVFMT_NOFILE) != 0},
                          {"globalHeader", (m->flags & AVFMT_GLOBALHEADER) != 0},
                          {"options", options_json(m->priv_class)}});
    }
    root["muxers"] = muxers;

    std::string s = root.dump();
    std::lock_guard lk(ctx->mu);
    ctx->caps_json = s;
    return s;
}

std::string system_info_json(rk_context* ctx) {
    json j;
#ifndef _WIN32
    // POSIX (the sanitizer builds): enough to label a log.
    utsname u{};
    j["os"] = uname(&u) == 0 ? std::format("{} {}", u.sysname, u.release) : "POSIX";
    std::string cpu_name;
    std::ifstream cpuinfo("/proc/cpuinfo");
    for (std::string line; cpu_name.empty() && std::getline(cpuinfo, line);)
        if (line.starts_with("model name") && line.find(':') != std::string::npos) cpu_name = line.substr(line.find(':') + 2);
    j["cpu"] = cpu_name;
    j["logicalCores"] = sysconf(_SC_NPROCESSORS_ONLN);
    j["ramGB"] = (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGE_SIZE) / (1024.0 * 1024 * 1024);
    json gpus = json::array();
#else
    // OS
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW vi{sizeof vi};
    if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) fn(&vi);
    j["os"] = std::format("Windows {} (build {})", vi.dwBuildNumber >= 22000 ? 11 : vi.dwMajorVersion, vi.dwBuildNumber);
    // CPU
    wchar_t cpu[256] = {};
    DWORD sz = sizeof cpu;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                 RRF_RT_REG_SZ, nullptr, cpu, &sz);
    j["cpu"] = narrow(cpu);
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    j["logicalCores"] = si.dwNumberOfProcessors;
    MEMORYSTATUSEX ms{sizeof ms};
    GlobalMemoryStatusEx(&ms);
    j["ramGB"] = (double)ms.ullTotalPhys / (1024.0 * 1024 * 1024);
    // GPUs
    json gpus = json::array();
    IDXGIFactory1* fac = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) {
        IDXGIAdapter1* ad = nullptr;
        for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d;
            ad->GetDesc1(&d);
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                const char* vendor = d.VendorId == 0x10DE ? "NVIDIA" : d.VendorId == 0x1002 ? "AMD" : d.VendorId == 0x8086 ? "Intel" : "other";
                gpus.push_back({{"name", narrow(d.Description)}, {"vendor", vendor}, {"vramMB", d.DedicatedVideoMemory / (1024 * 1024)}});
            }
            ad->Release();
        }
        fac->Release();
    }
#endif
    j["gpus"] = gpus;
    j["ffmpeg"] = {{"version", ctx->ffmpeg.version},
                   {"dir", ctx->ffmpeg.dir},
                   {"privateDllNames", ctx->ffmpeg.privateNames},
                   {"license", ctx->ffmpeg.license},
                   {"libavcodec", std::format("{}.{}.{}", AV_VERSION_MAJOR(ctx->ffmpeg.avcodec), AV_VERSION_MINOR(ctx->ffmpeg.avcodec), AV_VERSION_MICRO(ctx->ffmpeg.avcodec))},
                   {"libavformat", std::format("{}.{}.{}", AV_VERSION_MAJOR(ctx->ffmpeg.avformat), AV_VERSION_MINOR(ctx->ffmpeg.avformat), AV_VERSION_MICRO(ctx->ffmpeg.avformat))},
                   {"libavfilter", std::format("{}.{}.{}", AV_VERSION_MAJOR(ctx->ffmpeg.avfilter), AV_VERSION_MINOR(ctx->ffmpeg.avfilter), AV_VERSION_MICRO(ctx->ffmpeg.avfilter))},
                   {"configuration", ctx->ffmpeg.configuration}};
    j["host"] = ctx->host_name;
    return j.dump();
}

}  // namespace rk
