#include "transcode.h"

#include "export.h"
#include "fallback.h"
#include "util.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <random>
#include <cmath>
#include <nlohmann/json.hpp>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace rk {

namespace {

struct InputDeleter { void operator()(AVFormatContext* c) const { avformat_close_input(&c); } };
using InputPtr = std::unique_ptr<AVFormatContext, InputDeleter>;
struct SwrDeleter { void operator()(SwrContext* s) const { swr_free(&s); } };
struct SwsDeleter { void operator()(SwsContext* s) const { sws_freeContext(s); } };

InputPtr open_input(const std::string& path, std::string& err) {
    AVFormatContext* ic = nullptr;
    int r = avformat_open_input(&ic, path.c_str(), nullptr, nullptr);
    if (r < 0) {
        err = "Cannot open " + path + ": " + av_err(r);
        return nullptr;
    }
    InputPtr p(ic);
    if ((r = avformat_find_stream_info(ic, nullptr)) < 0) {
        err = "Cannot read the streams of " + path + ": " + av_err(r);
        return nullptr;
    }
    return p;
}

int best_video(AVFormatContext* ic) {
    int v = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (v >= 0 && (ic->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC)) v = -1;  // cover art isn't video
    return v;
}

std::vector<int> audio_streams(AVFormatContext* ic) {
    std::vector<int> out;
    for (unsigned i = 0; i < ic->nb_streams; ++i)
        if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) out.push_back((int)i);
    return out;
}

std::string tag(AVDictionary* d, const char* key) {
    auto* e = av_dict_get(d, key, nullptr, 0);
    return e ? e->value : "";
}

AVRational video_rate(AVFormatContext* ic, AVStream* st) {
    AVRational r = av_guess_frame_rate(ic, st, nullptr);
    if (r.num <= 0 || r.den <= 0) r = {25, 1};
    return r;
}

std::string layout_name(const AVChannelLayout& l) {
    AVChannelLayout named{};
    // Files without a channel map (plain WAV): name it by channel count ("mono", "stereo", "5.1").
    if (l.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&named, l.nb_channels);
    else av_channel_layout_copy(&named, &l);
    char buf[128] = {};
    av_channel_layout_describe(&named, buf, sizeof buf);
    av_channel_layout_uninit(&named);
    return buf;
}

double stream_time(int64_t ts, AVRational tb, int64_t start) {
    if (ts == AV_NOPTS_VALUE) return -1;
    return (ts - (start == AV_NOPTS_VALUE ? 0 : start)) * av_q2d(tb);
}

struct AudioRt {
    int stream = -1;
    CodecCtxPtr dec;
    std::unique_ptr<SwrContext, SwrDeleter> swr;
    AVChannelLayout layout{};  // what the export input was declared with (fixed for the whole run)
    int out_rate = 0;
    // What swr currently expects. A stream can change format, rate or channels mid-file
    // (TV recordings, concatenated files); swr is then rebuilt to keep the declared output.
    AVChannelLayout in_layout{};
    AVSampleFormat in_fmt = AV_SAMPLE_FMT_NONE;
    int in_rate = 0;
    std::vector<uint32_t> export_inputs;  // indices into the export's audio inputs fed by this stream
    double seconds = 0;
    ~AudioRt() {
        av_channel_layout_uninit(&layout);
        av_channel_layout_uninit(&in_layout);
    }
};

// The layout a decoded frame really has (an unspecified order becomes the default for its count).
AVChannelLayout frame_layout(const AVFrame* f) {
    AVChannelLayout l{};
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&l, f->ch_layout.nb_channels);
    else av_channel_layout_copy(&l, &f->ch_layout);
    return l;
}

// (Re)builds swr to convert from the given input to the stream's declared output.
bool setup_swr(AudioRt& a, const AVChannelLayout& in_layout, AVSampleFormat in_fmt, int in_rate) {
    SwrContext* swr = nullptr;
    swr_alloc_set_opts2(&swr, &a.layout, AV_SAMPLE_FMT_FLTP, a.out_rate, &in_layout, in_fmt, in_rate, 0, nullptr);
    if (!swr || swr_init(swr) < 0) {
        swr_free(&swr);
        return false;
    }
    a.swr.reset(swr);
    av_channel_layout_uninit(&a.in_layout);
    av_channel_layout_copy(&a.in_layout, &in_layout);
    a.in_fmt = in_fmt;
    a.in_rate = in_rate;
    return true;
}

// ---- decoding on the GPU (RK_TRANSCODE_HW_DECODE, _HEVC) ----
// NVDEC first (the fastest here), D3D11VA for AMD and Intel. Frames come back to system memory
// for the scene's filters. On an i5-14600KF with an RTX 3080 Ti (15 s of 4K60, median of 4):
// HEVC 10-bit was as fast or faster on the GPU (to NVENC 1080p 6.7 -> 5.5 s) with 25-86 % less
// processor time; H.264 was slower (to NVENC 1080p 4.9 -> 6.3 s: the processor decodes it at
// 330 fps, the GPU with its download at 185-200). Hence "HEVC only" as Transcode's default.
struct HwDecode {
    AVBufferRef* device = nullptr;
    AVPixelFormat hw_fmt = AV_PIX_FMT_NONE;  // the decoder's GPU frames
    AVPixelFormat sw_fmt = AV_PIX_FMT_NONE;  // what they download as (NV12, P010)
    const char* name = "";
    HwDecode() = default;
    HwDecode(const HwDecode&) = delete;
    HwDecode& operator=(const HwDecode&) = delete;
    ~HwDecode() { av_buffer_unref(&device); }
};

// get_format: the GPU format when offered (opaque holds it), else the first software one, so a
// stream the GPU turns down (a profile or size it lacks) decodes on the processor instead.
AVPixelFormat pick_hw_format(AVCodecContext* c, const AVPixelFormat* fmts) {
    const auto want = (AVPixelFormat)(intptr_t)c->opaque;
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == want) return *p;
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return AV_PIX_FMT_NONE;
}

enum class HwMode { Off, HevcOnly, All };
HwMode hw_decode_mode(uint32_t flags) {
    if (const char* e = getenv("REFLEKT_HWDEC"); e && *e) return e[0] == '1' ? HwMode::All : HwMode::Off;
    return (flags & RK_TRANSCODE_HW_DECODE) ? HwMode::All : (flags & RK_TRANSCODE_HW_DECODE_HEVC) ? HwMode::HevcOnly : HwMode::Off;
}

// Decodes the first video frame of ic (an opening of the file nothing has read from yet) with
// device: the format it downloads as, or NONE when the GPU didn't decode it.
AVPixelFormat trial_decode(InputPtr ic, AVBufferRef* device, AVPixelFormat hw_fmt) {
    const int vs = ic ? best_video(ic.get()) : -1;
    if (vs < 0) return AV_PIX_FMT_NONE;
    AVStream* st = ic->streams[vs];
    const AVCodec* dc = avcodec_find_decoder(st->codecpar->codec_id);
    CodecCtxPtr c(dc ? avcodec_alloc_context3(dc) : nullptr);
    PacketPtr pkt(av_packet_alloc());
    FramePtr f(av_frame_alloc()), sw(av_frame_alloc());
    if (!c || !pkt || !f || !sw) return AV_PIX_FMT_NONE;
    avcodec_parameters_to_context(c.get(), st->codecpar);
    c->pkt_timebase = st->time_base;
    c->hw_device_ctx = av_buffer_ref(device);
    c->opaque = (void*)(intptr_t)hw_fmt;
    c->get_format = pick_hw_format;
    if (avcodec_open2(c.get(), dc, nullptr) < 0) return AV_PIX_FMT_NONE;
    bool flushed = false;
    for (int packets = 0; packets < 300;) {  // one thread: a frame comes out after a few packets
        if (!flushed) {
            if (av_read_frame(ic.get(), pkt.get()) < 0) {
                avcodec_send_packet(c.get(), nullptr);
                flushed = true;
            } else {
                if (pkt->stream_index == vs) {
                    ++packets;
                    avcodec_send_packet(c.get(), pkt.get());
                }
                av_packet_unref(pkt.get());
            }
        }
        int r = avcodec_receive_frame(c.get(), f.get());
        if (r == 0) {
            if (f->format != hw_fmt || av_hwframe_transfer_data(sw.get(), f.get(), 0) < 0) return AV_PIX_FMT_NONE;
            return (AVPixelFormat)sw->format;
        }
        if (r != AVERROR(EAGAIN) || flushed) return AV_PIX_FMT_NONE;
    }
    return AV_PIX_FMT_NONE;
}

// Whether the GPU decodes this file's video: hw filled in when it does. Only the codecs that
// cost the processor most, in the 4:2:0 formats every GPU decoder takes.
bool probe_hw_decode(rk_context* ctx, const std::string& path, HwMode mode, HwDecode& hw) {
    std::string err;
    InputPtr ic = open_input(path, err);
    const int vs = ic ? best_video(ic.get()) : -1;
    if (vs < 0) return false;
    const AVCodecParameters* par = ic->streams[vs]->codecpar;
    const AVCodecID id = par->codec_id;
    if (mode == HwMode::HevcOnly && id != AV_CODEC_ID_HEVC) return false;  // the processor was faster
    if (!(id == AV_CODEC_ID_H264 || id == AV_CODEC_ID_HEVC || id == AV_CODEC_ID_AV1 || id == AV_CODEC_ID_VP9) ||
        !(par->format == AV_PIX_FMT_YUV420P || par->format == AV_PIX_FMT_YUV420P10LE)) {
        ctx->log.log(RK_LOG_INFO, "transcode: {} ({}) decodes on the processor: the GPU takes H.264, HEVC, AV1 and VP9 in 4:2:0", avcodec_get_name(id),
                     av_get_pix_fmt_name((AVPixelFormat)par->format) ? av_get_pix_fmt_name((AVPixelFormat)par->format) : "?");
        return false;
    }
    const AVCodec* dc = avcodec_find_decoder(id);
    if (!dc) return false;
    // The first trial reads from this opening; a later one, after a device that turned the
    // stream down, from a new one. Opening the file costs 0.2 s for 4K H.264 (stream probing
    // decodes its first frame), so the usual case opens it once here instead of twice.
    for (AVHWDeviceType type : {AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_D3D11VA}) {
        AVPixelFormat hw_fmt = AV_PIX_FMT_NONE;
        for (int i = 0; const AVCodecHWConfig* cfg = avcodec_get_hw_config(dc, i); ++i)
            if (cfg->device_type == type && (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
                hw_fmt = cfg->pix_fmt;
                break;
            }
        AVBufferRef* dev = nullptr;
        if (hw_fmt == AV_PIX_FMT_NONE || av_hwdevice_ctx_create(&dev, type, nullptr, nullptr, 0) < 0) continue;
        const AVPixelFormat sw = trial_decode(ic ? std::move(ic) : open_input(path, err), dev, hw_fmt);
        if (sw == AV_PIX_FMT_NONE) {
            av_buffer_unref(&dev);
            continue;
        }
        hw.device = dev;
        hw.hw_fmt = hw_fmt;
        hw.sw_fmt = sw;
        hw.name = av_hwdevice_get_type_name(type);
        ctx->log.log(RK_LOG_INFO, "transcode: {} decodes on the GPU ({}), frames come back as {}", avcodec_get_name(id), hw.name, av_get_pix_fmt_name(sw));
        return true;
    }
    ctx->log.log(RK_LOG_INFO, "transcode: no GPU here decodes this {} stream; decoding it on the processor", avcodec_get_name(id));
    return false;
}

// pass: 0 = the only pass, 1 = the analysis pass of two (writes nothing), 2 = the real encode of
// two. hw: decode the video on the GPU with it. Returns false when the job ended here (failed or
// cancelled; its state is set).
constexpr int kMaxSizeRedos = 2;

bool run_pass(rk_transcode* t, int pass, const HwDecode* hw) {
    Logger::set_current_phase(RK_PHASE_PRE_INIT);
    auto finish_with = [t](rk_result r, rk_transcode_state st, const std::string& err) {
        {
            std::lock_guard lk(t->mu);
            t->result = r;
            t->error = err;
        }
        if (!err.empty()) t->ctx->log.log(st == RK_TRANSCODE_CANCELLED ? RK_LOG_INFO : RK_LOG_ERROR, "transcode: {}", err);
        t->state = st;
        return false;
    };
    // Progress: the analysis pass (x264's fast first pass) is the lighter one.
    const double base = pass == 2 ? 0.4 : 0, span = pass == 0 ? 1 : pass == 1 ? 0.4 : 0.6;

    std::string err;
    InputPtr ic = open_input(t->input, err);
    if (!ic) return finish_with(RK_E_IO, RK_TRANSCODE_FAILED, err);
    const double duration = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0;
    t->ctx->log.log(RK_LOG_INFO, "transcode {} -> scene '{}' ({}, {:.2f} s)", t->input, t->scene.scene.name, ic->iformat->name, duration);

    json hints = json::parse(scene_host_hints(t->scene.scene));
    const bool want_video = hints["video"].value("used", true);
    std::vector<int> wanted_tracks;
    if (hints["audio"].value("used", true))
        for (auto& v : hints["audio"].value("tracks", json::array({-1}))) wanted_tracks.push_back(int_or(v, -1));

    // ---- video decoder ----
    int vs = want_video ? best_video(ic.get()) : -1;
    CodecCtxPtr vdec;
    rk_stream_info vinfo{sizeof vinfo};
    AVRational fps{25, 1};
    AVPixelFormat native = AV_PIX_FMT_NONE;
    if (vs >= 0) {
        AVStream* st = ic->streams[vs];
        const AVCodec* dc = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dc) return finish_with(RK_E_UNSUPPORTED, RK_TRANSCODE_FAILED, std::string("No decoder for ") + avcodec_get_name(st->codecpar->codec_id));
        vdec.reset(checked(avcodec_alloc_context3(dc)));
        avcodec_parameters_to_context(vdec.get(), st->codecpar);
        vdec->pkt_timebase = st->time_base;
        vdec->thread_count = 0;
        if (hw) {
            vdec->hw_device_ctx = av_buffer_ref(hw->device);
            vdec->opaque = (void*)(intptr_t)hw->hw_fmt;
            vdec->get_format = pick_hw_format;
        }
        if (int r = avcodec_open2(vdec.get(), dc, nullptr); r < 0)
            return finish_with(RK_E_UNSUPPORTED, RK_TRANSCODE_FAILED, std::string("Cannot open the ") + dc->name + " decoder: " + av_err(r));
        fps = video_rate(ic.get(), st);
        // GPU frames enter the graph in the format they download as.
        native = hw ? hw->sw_fmt : vdec->pix_fmt != AV_PIX_FMT_NONE ? vdec->pix_fmt : (AVPixelFormat)st->codecpar->format;
        if (native == AV_PIX_FMT_NONE) return finish_with(RK_E_UNSUPPORTED, RK_TRANSCODE_FAILED, "Unknown pixel format in the video stream.");
        vinfo.width = st->codecpar->width;
        vinfo.height = st->codecpar->height;
        AVRational sar = st->sample_aspect_ratio.num > 0 ? st->sample_aspect_ratio : st->codecpar->sample_aspect_ratio;
        vinfo.par_num = sar.num > 0 ? sar.num : 1;
        vinfo.par_den = sar.den > 0 ? sar.den : 1;
        vinfo.fps_num = fps.num;
        vinfo.fps_den = fps.den;
        vinfo.timebase_num = fps.den;  // pts = frame number
        vinfo.timebase_den = fps.num;
        switch (st->codecpar->field_order) {
            case AV_FIELD_TT: case AV_FIELD_TB: vinfo.field_order = RK_FIELD_TFF; break;
            case AV_FIELD_BB: case AV_FIELD_BT: vinfo.field_order = RK_FIELD_BFF; break;
            default: vinfo.field_order = RK_FIELD_PROGRESSIVE;
        }
        vinfo.pixel_format = RK_PIX_BGRA8;  // unused: native format below
        vinfo.color_range = st->codecpar->color_range;
        vinfo.color_space = st->codecpar->color_space;
        vinfo.color_primaries = st->codecpar->color_primaries;
        vinfo.color_transfer = st->codecpar->color_trc;
        auto* d = av_pix_fmt_desc_get(native);
        vinfo.has_alpha = d && (d->flags & AV_PIX_FMT_FLAG_ALPHA) ? 1 : 0;
        vinfo.total_frames = duration > 0 ? (int64_t)std::llround(duration * av_q2d(fps)) : -1;
    }

    // ---- audio decoders: one per source stream a scene track needs ----
    // Host track -1 (the "sequence mix") is the file's first audio stream; track n is stream n.
    std::vector<int> astreams = audio_streams(ic.get());
    std::vector<std::unique_ptr<AudioRt>> audio;
    std::vector<rk_audio_info> ainfo;
    std::vector<std::string> alayout;  // keeps channel_layout strings alive
    alayout.reserve(wanted_tracks.size());
    for (int track : wanted_tracks) {
        size_t si = track < 0 ? 0 : (size_t)track;
        if (si >= astreams.size()) continue;
        int sidx = astreams[si];
        AudioRt* rt = nullptr;
        for (auto& a : audio)
            if (a->stream == sidx) rt = a.get();
        if (!rt) {
            auto a = std::make_unique<AudioRt>();
            a->stream = sidx;
            AVStream* st = ic->streams[sidx];
            const AVCodec* dc = avcodec_find_decoder(st->codecpar->codec_id);
            if (!dc) {
                t->ctx->log.log(RK_LOG_WARN, "audio stream {}: no decoder for {}; skipped", sidx, avcodec_get_name(st->codecpar->codec_id));
                continue;
            }
            a->dec.reset(checked(avcodec_alloc_context3(dc)));
            avcodec_parameters_to_context(a->dec.get(), st->codecpar);
            a->dec->pkt_timebase = st->time_base;
            if (int r = avcodec_open2(a->dec.get(), dc, nullptr); r < 0) {
                t->ctx->log.log(RK_LOG_WARN, "audio stream {}: cannot open decoder ({}); skipped", sidx, av_err(r));
                continue;
            }
            if (a->dec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&a->layout, a->dec->ch_layout.nb_channels);
            else av_channel_layout_copy(&a->layout, &a->dec->ch_layout);
            a->out_rate = a->dec->sample_rate;
            if (!setup_swr(*a, a->layout, a->dec->sample_fmt, a->dec->sample_rate)) {
                t->ctx->log.log(RK_LOG_WARN, "audio stream {}: cannot convert its samples; skipped", sidx);
                continue;
            }
            rt = a.get();
            audio.push_back(std::move(a));
        }
        rk_audio_info ai{sizeof ai};
        ai.sample_rate = rt->out_rate;
        ai.channels = rt->layout.nb_channels;
        alayout.push_back(layout_name(rt->layout));
        ai.channel_layout = alayout.back().c_str();
        ai.planar_float = 1;
        ai.track_index = track;
        rt->export_inputs.push_back((uint32_t)ainfo.size());
        ainfo.push_back(ai);
    }
    if (vs < 0 && ainfo.empty()) return finish_with(RK_E_UNSUPPORTED, RK_TRANSCODE_FAILED, "The file has no video or audio this scene can use.");

    // ---- chapters ----
    std::vector<rk_chapter> chapters;
    std::vector<std::string> titles;
    titles.reserve(ic->nb_chapters);
    for (unsigned i = 0; i < ic->nb_chapters; ++i) {
        AVChapter* c = ic->chapters[i];
        titles.push_back(tag(c->metadata, "title"));
        rk_chapter ch{sizeof ch};
        ch.start_us = av_rescale_q(c->start, c->time_base, {1, 1000000});
        ch.end_us = av_rescale_q(c->end, c->time_base, {1, 1000000});
        ch.title = titles.back().c_str();
        chapters.push_back(ch);
    }

    // ---- export ----
    rk_export_desc d{sizeof d};
    d.scene = &t->scene;
    d.host_output_path = t->output.c_str();
    d.video = vs >= 0 ? &vinfo : nullptr;
    d.audio = ainfo.data();
    d.audio_count = (uint32_t)ainfo.size();
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();
    d.flags = t->flags & ~(RK_TRANSCODE_HW_DECODE | RK_TRANSCODE_HW_DECODE_HEVC);
    rk_export* exr = nullptr;
    t->ctx->returned().last_error.clear();  // this thread's; export_begin reports bad input there
    rk_result br = export_begin(t->ctx, &d, &exr, native, pass, t->pass_dir, hw ? hw->device : nullptr, t->size_scale, t->input);
    std::unique_ptr<rk_export, void (*)(rk_export*)> ex(exr, export_destroy);
    if (br != RK_OK) {
        std::string msg = ex ? ex->error : "";
        if (msg.empty()) msg = t->ctx->returned().last_error;
        return finish_with(br, RK_TRANSCODE_FAILED, msg.empty() ? "The export could not start." : msg);
    }

    // Cancellation must reach a blocked writer even when the decoder is done
    // and this thread is waiting in export_finish. Unpublish before destroying ex.
    struct ActiveExport {
        rk_transcode* job;
        ~ActiveExport() {
            std::lock_guard lk(job->mu);
            job->active_export = nullptr;
        }
    } active{t};
    {
        std::lock_guard lk(t->mu);
        t->active_export = ex.get();
    }
    // A second attempt would broadcast a live output all over again.
    ex->redo_if_oversize = pass != 1 && t->size_redos < kMaxSizeRedos &&
                           std::all_of(ex->targets.begin(), ex->targets.end(), [](const auto& target) { return target->is_file; });

    // ---- decode loop ----
    PacketPtr pkt(checked(av_packet_alloc()));
    FramePtr frame(checked(av_frame_alloc()));
    FramePtr conv;
    VideoFramePool conv_pool;
    FramePtr download(checked(av_frame_alloc()));  // GPU frames, downloaded
    VideoFramePool download_pool;
    std::unique_ptr<SwsContext, SwsDeleter> sws;
    int64_t next_index = 0;
    double video_seconds = 0;
    const int64_t vstart = vs >= 0 ? ic->streams[vs]->start_time : 0;
    bool ok = true;

    auto push_video = [&](AVFrame* f) -> bool {
        int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
        double secs = stream_time(ts, ic->streams[vs]->time_base, vstart);
        int64_t idx = secs >= 0 ? (int64_t)std::llround(secs * av_q2d(fps)) : next_index;
        if (idx < next_index) return true;  // a frame for a slot already filled (VFR source): drop
        FramePtr out;
        if (f->format != native || f->width != vinfo.width || f->height != vinfo.height) {
            // The stream changed format or size mid-way: bring it back to the format the graph was built for.
            sws.reset(sws_getCachedContext(sws.release(), f->width, f->height, (AVPixelFormat)f->format, vinfo.width, vinfo.height, native,
                                           SWS_BICUBIC, nullptr, nullptr, nullptr));
            conv.reset(checked(av_frame_alloc()));
            conv->format = native;
            conv->width = vinfo.width;
            conv->height = vinfo.height;
            if (!sws) {
                err = "Cannot create a video conversion context.";
                return false;
            }
            if (!conv_pool.get_buffer(conv.get())) {
                err = "Cannot allocate a converted video frame.";
                return false;
            }
            if (sws_scale(sws.get(), f->data, f->linesize, 0, f->height, conv->data, conv->linesize) <= 0) {
                err = "Cannot convert a video frame.";
                return false;
            }
            av_frame_copy_props(conv.get(), f);
            out = std::move(conv);
        } else {
            out.reset(av_frame_clone(f));
        }
        if (!out) {
            err = "Cannot copy a decoded video frame.";
            return false;
        }
        out->pts = idx;
        out->duration = 1;
        next_index = idx + 1;
        video_seconds = secs;
        return export_push_frame(ex.get(), std::move(out)) == RK_OK;
    };
    // Damaged data in an otherwise readable file (a bad packet from a camera or a
    // recording cut short) is skipped, as ffmpeg does; only a lot of it fails the job.
    int bad_data = 0;
    auto tolerable = [&](int r, const char* where) {
        if (r != AVERROR_INVALIDDATA || ++bad_data > 100) return false;
        if (bad_data <= 5) t->ctx->log.log(RK_LOG_WARN, "transcode: damaged data in the {} stream skipped ({})", where, av_err(r));
        return true;
    };
    auto drain_video = [&]() -> bool {
        for (;;) {
            int r = avcodec_receive_frame(vdec.get(), frame.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) {
                if (tolerable(r, "video")) continue;
                err = "Video decoder failed: " + av_err(r);
                return false;
            }
            AVFrame* f = frame.get();
            if (hw && f->format == hw->hw_fmt) {  // download it into a pooled frame
                download->format = hw->sw_fmt;
                download->width = f->width;
                download->height = f->height;
                if (!download_pool.get_buffer(download.get())) {
                    av_frame_unref(f);
                    err = "Cannot allocate a frame for the GPU's picture.";
                    return false;
                }
                if (int dr = av_hwframe_transfer_data(download.get(), f, 0); dr < 0) {
                    av_frame_unref(f);
                    av_frame_unref(download.get());
                    err = "Cannot copy a decoded frame from the GPU: " + av_err(dr);
                    return false;
                }
                av_frame_copy_props(download.get(), f);
                av_frame_unref(f);
                f = download.get();
            }
            bool pushed = push_video(f);
            av_frame_unref(f);
            if (!pushed) return false;
        }
    };
    // Converts in_n samples (nullptr, 0: what swr still buffers) to the declared output and
    // feeds them to the export.
    auto convert_audio = [&](AudioRt& a, const uint8_t** in, int in_n) -> bool {
        int out_n = swr_get_out_samples(a.swr.get(), in_n);
        if (out_n < 0) {
            err = "Cannot size converted audio samples: " + av_err(out_n);
            return false;
        }
        if (out_n == 0) return true;
        FramePtr fl(checked(av_frame_alloc()));
        fl->format = AV_SAMPLE_FMT_FLTP;
        fl->nb_samples = out_n;
        av_channel_layout_copy(&fl->ch_layout, &a.layout);
        fl->sample_rate = a.out_rate;
        if (int ar = av_frame_get_buffer(fl.get(), 0); ar < 0) {
            err = "Cannot allocate converted audio samples: " + av_err(ar);
            return false;
        }
        int n = swr_convert(a.swr.get(), fl->extended_data, out_n, in, in_n);
        if (n < 0) {
            err = "Cannot convert audio samples: " + av_err(n);
            return false;
        }
        if (n <= 0) return true;
        fl->nb_samples = n;
        for (size_t i = 0; i < a.export_inputs.size(); ++i) {
            const uint32_t idx = a.export_inputs[i];
            FramePtr pushed = (i + 1 == a.export_inputs.size()) ? std::move(fl) : FramePtr(av_frame_clone(fl.get()));
            if (!pushed || export_push_audio_frame(ex.get(), idx, std::move(pushed)) != RK_OK) return false;
        }
        return true;
    };
    auto drain_audio = [&](AudioRt& a) -> bool {
        for (;;) {
            int r = avcodec_receive_frame(a.dec.get(), frame.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) {
                if (tolerable(r, "audio")) continue;
                err = "Audio decoder failed: " + av_err(r);
                return false;
            }
            const int in_rate = frame->sample_rate > 0 ? frame->sample_rate : a.in_rate;
            AVChannelLayout in_layout = frame_layout(frame.get());
            const auto in_fmt = static_cast<AVSampleFormat>(frame->format);
            if (in_fmt != a.in_fmt || in_rate != a.in_rate || av_channel_layout_compare(&in_layout, &a.in_layout) != 0) {
                // Keep what the old converter still holds, then convert the new input to the
                // same declared output: the export can't change rate or channels mid-file.
                bool flushed = convert_audio(a, nullptr, 0);
                bool rebuilt = flushed && setup_swr(a, in_layout, in_fmt, in_rate);
                if (rebuilt)
                    t->ctx->log.log(RK_LOG_INFO, "audio stream {}: input changed to {} Hz, {} ch, {}; converting to {} Hz, {} ch",
                                    a.stream, in_rate, in_layout.nb_channels, av_get_sample_fmt_name(in_fmt) ? av_get_sample_fmt_name(in_fmt) : "?",
                                    a.out_rate, a.layout.nb_channels);
                else if (flushed)
                    err = "Cannot convert audio samples after the stream's format changed.";
                av_channel_layout_uninit(&in_layout);
                if (!rebuilt) {
                    av_frame_unref(frame.get());
                    return false;
                }
            } else {
                av_channel_layout_uninit(&in_layout);
            }
            a.seconds += (double)frame->nb_samples / in_rate;
            bool pushed = convert_audio(a, (const uint8_t**)frame->extended_data, frame->nb_samples);
            av_frame_unref(frame.get());
            if (!pushed) return false;
        }
    };
    auto report = [&] {
        double pos = video_seconds;
        for (auto& a : audio) pos = std::max(pos, a->seconds);
        t->fraction = base + span * (duration > 0 ? std::min(1.0, pos / duration) : 0);
        rk_progress p{sizeof p};
        export_progress(ex.get(), &p);
        t->frames = p.frames_encoded;
        t->fps = p.encode_fps;
        t->bytes = p.bytes_written;
    };

    Logger::set_current_phase(RK_PHASE_ENCODE);
    int64_t packets = 0;
    while (ok && !t->cancel) {
        int r = av_read_frame(ic.get(), pkt.get());
        if (r == AVERROR_EOF) break;
        if (r < 0) {
            err = "Cannot read the input: " + av_err(r);
            ok = false;
            break;
        }
        // A decoder that is full (EAGAIN) is drained, then given the packet again.
        if (pkt->stream_index == vs) {
            int s = avcodec_send_packet(vdec.get(), pkt.get());
            if (s == AVERROR(EAGAIN)) {
                ok = drain_video();
                if (ok) s = avcodec_send_packet(vdec.get(), pkt.get());
            }
            if (ok && s < 0 && !tolerable(s, "video")) {
                err = "Video decoder rejected a packet: " + av_err(s);
                ok = false;
            }
            if (ok) ok = drain_video();
        } else {
            for (auto& a : audio)
                if (a->stream == pkt->stream_index) {
                    int s = avcodec_send_packet(a->dec.get(), pkt.get());
                    if (s == AVERROR(EAGAIN)) {
                        ok = drain_audio(*a);
                        if (ok) s = avcodec_send_packet(a->dec.get(), pkt.get());
                    }
                    if (ok && s < 0 && !tolerable(s, "audio")) {
                        err = "Audio decoder rejected a packet: " + av_err(s);
                        ok = false;
                    }
                    if (ok) ok = drain_audio(*a);
                    break;
                }
        }
        av_packet_unref(pkt.get());
        if ((++packets & 31) == 0) report();
    }
    // Flush decoders.
    if (ok && !t->cancel) {
        if (vdec) {
            int r = avcodec_send_packet(vdec.get(), nullptr);
            if (r < 0 && r != AVERROR_EOF) {
                err = "Cannot flush the video decoder: " + av_err(r);
                ok = false;
            }
            if (ok) ok = drain_video();
        }
        for (auto& a : audio) {
            if (!ok) break;
            int r = avcodec_send_packet(a->dec.get(), nullptr);
            if (r < 0 && r != AVERROR_EOF) {
                err = "Cannot flush an audio decoder: " + av_err(r);
                ok = false;
            }
            if (ok) ok = drain_audio(*a);
            if (ok) ok = convert_audio(*a, nullptr, 0);  // a resampler (after a rate change) holds a tail
        }
    }
    const bool decode_failed = !ok && !t->cancel;
    if (t->cancel || decode_failed) export_cancel(ex.get());
    rk_result fr = export_finish(ex.get());
    report();
    if (t->cancel && (fr != RK_OK || pass == 1 || ex->size_over > 1))
        return finish_with(RK_E_CANCELLED, RK_TRANSCODE_CANCELLED, "cancelled");
    if (decode_failed || fr != RK_OK) {
        std::string msg = !err.empty() ? err : (ex->error.empty() ? "The export failed." : ex->error);
        return finish_with(decode_failed ? RK_E_IO : fr, RK_TRANSCODE_FAILED, msg);
    }
    t->fraction = base + span;
    if (pass == 1) return true;  // statistics written; the real encode follows
    if (ex->redo_if_oversize && ex->size_over > 1) {
        // The encoder went past its rate ceiling: the same encode with a budget smaller by the
        // overshoot and 3 % more.
        t->size_scale = std::clamp(t->size_scale * 0.97 / ex->size_over, 0.05, 1.0);  // as export.cpp uses it
        ++t->size_redos;
        t->size_redo = true;
        t->ctx->log.log(RK_LOG_WARN, "transcode: {:.0f} % of the size target; encoding again with {:.0f} % of the budget", ex->size_over * 100,
                        t->size_scale * 100);
        return true;
    }
    finish_with(RK_OK, RK_TRANSCODE_DONE, "");
    return true;
}

// A size limit on x264 or x265 (unless the node says "twoPass": false) can use two passes:
// Transcode can read its file twice, Premiere can't. Not for Scene Test, which writes nothing.
bool wants_two_pass(const rk_transcode* t) {
    if (t->flags & RK_EXPORT_NULL_OUTPUT) return false;
    const auto graph = resolve_graph(t->scene.scene);
    for (const auto& chain : graph.chains) {
        const Node& n = *chain.encoder;
        if (n.media() != Media::Video || size_target_mb(n) <= 0) continue;
        const json& g = n.data["global"];
        const std::string enc = n.str("encoder");
        // Capped CRF needs no analysis pass: only a bitrate encode gets two.
        if ((enc == "libx264" || enc == "libx265") && !size_target_keeps_quality(n) &&
            !(g.contains("twoPass") && g["twoPass"].is_boolean() && !g["twoPass"].get<bool>()))
            return true;
    }
    return false;
}

// Cancelled after a pass that wanted another one: the job ends here, cancelled.
void cancelled_between_passes(rk_transcode* t) {
    t->size_redo = false;
    if (t->state != RK_TRANSCODE_RUNNING) return;
    std::lock_guard lk(t->mu);
    t->result = RK_E_CANCELLED;
    t->error = "cancelled";
    t->state = RK_TRANSCODE_CANCELLED;
}

void run(rk_transcode* t) {
    bool two = wants_two_pass(t);
    if (two) {  // the bitrate comes from the length: without one, the passes couldn't agree
        std::string err;
        InputPtr ic = open_input(t->input, err);
        two = ic && ic->duration > 0 && best_video(ic.get()) >= 0;
    }
    // Probed once for both passes; the device lives as long as the job.
    HwDecode hwdec;
    const HwMode mode = hw_decode_mode(t->flags);
    const HwDecode* hw = mode != HwMode::Off && probe_hw_decode(t->ctx, t->input, mode, hwdec) ? &hwdec : nullptr;
    t->gpu_decode = hw ? 1 : 0;
    if (!two) {
        while (run_pass(t, 0, hw) && t->size_redo && !t->cancel) t->size_redo = false;
        if (t->size_redo) cancelled_between_passes(t);
        return;
    }
    std::error_code ec;
    std::random_device rd;
    const auto temp = std::filesystem::temp_directory_path(ec);
    const auto dir = temp / std::format("reflekt-2pass-{:08x}{:08x}", rd(), rd());
    // Only remove a directory this job actually created, including on exceptions.
    if (ec || !std::filesystem::create_directory(dir, ec)) {
        std::lock_guard lk(t->mu);
        t->result = RK_E_IO;
        t->error = "Cannot create a temporary folder for two-pass encoding. Check the temporary folder and free disk space.";
        t->state = RK_TRANSCODE_FAILED;
        return;
    }
    struct Cleanup {
        const std::filesystem::path& folder;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(folder, ignored);
        }
    } cleanup{dir};
    const auto utf8 = dir.u8string();
    t->pass_dir.assign(utf8.begin(), utf8.end());
    t->passes = 2;
    t->ctx->log.log(RK_LOG_INFO, "transcode: two passes for the size limit (statistics in {})", t->pass_dir);
    if (run_pass(t, 1, hw) && !t->cancel) {
        t->pass = 2;
        while (run_pass(t, 2, hw) && t->size_redo && !t->cancel) t->size_redo = false;
        if (t->size_redo) cancelled_between_passes(t);
    } else if (t->cancel) {
        cancelled_between_passes(t);
    }
}

}  // namespace

std::string media_probe_json(const std::string& path, std::string& err) {
    InputPtr ic = open_input(path, err);
    if (!ic) return "";
    json j;
    j["path"] = path;
    j["format"] = ic->iformat->name;
    j["durationSec"] = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0.0;
    int vs = best_video(ic.get());
    if (vs >= 0) {
        AVStream* st = ic->streams[vs];
        auto* cp = st->codecpar;
        auto* d = av_pix_fmt_desc_get((AVPixelFormat)cp->format);
        AVRational r = video_rate(ic.get(), st);
        const char* fo = cp->field_order == AV_FIELD_TT || cp->field_order == AV_FIELD_TB ? "tff"
                       : cp->field_order == AV_FIELD_BB || cp->field_order == AV_FIELD_BT ? "bff" : "progressive";
        auto name = [](const char* s) { return s ? std::string(s) : std::string("unknown"); };
        j["video"] = {{"codec", avcodec_get_name(cp->codec_id)},
                      {"width", cp->width},
                      {"height", cp->height},
                      {"fps", av_q2d(r)},
                      {"pixelFormat", d ? d->name : "unknown"},
                      {"bitDepth", d ? d->comp[0].depth : 8},
                      {"fieldOrder", fo},
                      {"colorRange", name(av_color_range_name(cp->color_range))},
                      {"colorSpace", name(av_color_space_name(cp->color_space))},
                      {"colorPrimaries", name(av_color_primaries_name(cp->color_primaries))},
                      {"colorTransfer", name(av_color_transfer_name(cp->color_trc))},
                      {"hasAlpha", d && (d->flags & AV_PIX_FMT_FLAG_ALPHA) != 0},
                      {"frames", ic->duration > 0 ? std::llround(ic->duration / (double)AV_TIME_BASE * av_q2d(r)) : -1}};
    } else {
        j["video"] = nullptr;
    }
    j["audio"] = json::array();
    for (int i : audio_streams(ic.get())) {
        auto* cp = ic->streams[i]->codecpar;
        j["audio"].push_back({{"index", i},
                              {"codec", avcodec_get_name(cp->codec_id)},
                              {"channels", cp->ch_layout.nb_channels},
                              {"layout", layout_name(cp->ch_layout)},
                              {"sampleRate", cp->sample_rate},
                              {"language", tag(ic->streams[i]->metadata, "language")},
                              {"title", tag(ic->streams[i]->metadata, "title")}});
    }
    j["chapters"] = json::array();
    for (unsigned i = 0; i < ic->nb_chapters; ++i) {
        AVChapter* c = ic->chapters[i];
        j["chapters"].push_back({{"startSec", c->start * av_q2d(c->time_base)}, {"endSec", c->end * av_q2d(c->time_base)}, {"title", tag(c->metadata, "title")}});
    }
    return j.dump();
}

rk_result transcode_start(rk_context* ctx, const rk_transcode_desc* d, rk_transcode** out) {
    if (!d || !d->scene || !d->input_path || !out) return RK_E_INVALID_ARG;
    auto t = std::make_unique<rk_transcode>();
    t->ctx = ctx;
    t->scene.ctx = d->scene->ctx;
    t->scene.scene = d->scene->scene;  // leave caller-owned result buffers on the caller's thread
    // Swapped here rather than in each pass's export, so the two-pass choice and the decoder
    // see the encoder that will run (fallback.h).
    for (const auto& sub : apply_encoder_fallbacks(ctx, t->scene.scene))
        ctx->log.log(RK_LOG_WARN, "[I_ENCODER_FALLBACK] {}: {}", sub.nodeId, encoder_fallback_message(sub));
    t->input = d->input_path;
    t->output = d->output_path ? d->output_path : "";
    t->flags = d->flags;
    rk_transcode* raw = t.get();
    t->worker = std::thread([raw] {
        try {
            run(raw);
        } catch (const std::exception& e) {
            std::lock_guard lk(raw->mu);
            raw->result = dynamic_cast<const std::bad_alloc*>(&e) ? RK_E_OUT_OF_MEMORY : RK_E_INTERNAL;
            raw->error = e.what();
            raw->state = RK_TRANSCODE_FAILED;
        }
    });
    *out = t.release();
    return RK_OK;
}

}  // namespace rk
