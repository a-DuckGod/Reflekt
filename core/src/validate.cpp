// Semantic validation shared by every host: the editor shows these findings on
// nodes, the plug-in refuses to export while errors remain, the CLI prints them.
#include "context.h"
#include "postprocess.h"
#include "util.h"

#include <algorithm>
#include <set>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavformat/avio.h>
#include <libavutil/channel_layout.h>
#include <libavutil/pixdesc.h>
}

namespace rk {

namespace {

const std::set<std::string> kGplEncoders = {"libx264", "libx264rgb", "libx265", "libxvid", "libxavs2", "libxeve"};
const std::set<std::string> kNonfreeEncoders = {"libfdk_aac"};

template <class T>
std::vector<T> supported(const AVCodec* c, AVCodecConfig cfg) {
    const void* p = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(nullptr, c, cfg, 0, &p, &n) < 0 || !p) return {};
    auto* arr = static_cast<const T*>(p);
    return std::vector<T>(arr, arr + n);
}

int depth_of(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d ? d->comp[0].depth : 0;
}
bool has_alpha(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
}
bool is_hwaccel(AVPixelFormat f) {
    auto* d = av_pix_fmt_desc_get(f);
    return d && (d->flags & AV_PIX_FMT_FLAG_HWACCEL);
}

std::string join_pix_fmts(const std::vector<AVPixelFormat>& v, size_t max = 8) {
    std::string s;
    size_t n = 0;
    for (auto f : v) {
        if (is_hwaccel(f)) continue;
        if (n++ == max) { s += ", …"; break; }
        if (!s.empty()) s += ", ";
        s += av_get_pix_fmt_name(f);
    }
    return s;
}

bool is_hdr_transfer(const std::string& t) { return t == "smpte2084" || t == "arib-std-b67"; }

void check_encoder(rk_context* ctx, const Node& n, const Node* input, std::vector<Finding>& out) {
    auto add = [&](Severity s, std::string code, std::string msg, bool overridable = false) {
        out.push_back({s, n.id, std::move(code), std::move(msg), overridable});
    };
    std::string name = n.str("encoder");
    const AVCodec* c = avcodec_find_encoder_by_name(name.c_str());
    if (!c) {
        if (kGplEncoders.count(name))
            add(Severity::Error, "E_ENCODER_NEEDS_GPL", name + " is only available in a GPL build of FFmpeg. Point Reflekt to a GPL FFmpeg 8.x build in Settings.");
        else if (kNonfreeEncoders.count(name))
            add(Severity::Error, "E_ENCODER_NEEDS_NONFREE", name + " needs an FFmpeg you build yourself with --enable-nonfree (it cannot be redistributed).");
        else
            add(Severity::Error, "E_ENCODER_NOT_FOUND", "Encoder '" + name + "' is not available in the loaded FFmpeg (" + ctx->ffmpeg.version + ").");
        return;
    }
    Media m = n.media();
    if ((m == Media::Video) != (c->type == AVMEDIA_TYPE_VIDEO)) {
        add(Severity::Error, "E_MEDIA_MISMATCH", name + " is an " + std::string(c->type == AVMEDIA_TYPE_VIDEO ? "video" : "audio") + " encoder but the node is set to " + n.str("media") + ".");
        return;
    }
    if ((c->capabilities & AV_CODEC_CAP_EXPERIMENTAL) && !n.data.value("allowExperimental", false))
        add(Severity::Error, "E_EXPERIMENTAL", name + " is marked experimental by FFmpeg. Turn on 'Allow experimental' to use it.");
    if (is_hw_encoder_name(name)) {
        auto p = probe_hw_encoder(ctx, name);
        if (!p.usable) add(Severity::Error, "E_ENCODER_UNAVAILABLE", name + " can't run on this machine: " + p.reason);
    }

    if (c->type == AVMEDIA_TYPE_VIDEO) {
        auto fmts = supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT);
        std::string pf = n.str("pixelFormat", "auto");
        int max_depth = 0;
        bool any_alpha = false;
        for (auto f : fmts) {
            if (is_hwaccel(f)) continue;
            max_depth = std::max(max_depth, depth_of(f));
            any_alpha |= has_alpha(f);
        }
        int chosen_depth = 0;
        if (pf != "auto" && !pf.empty()) {
            AVPixelFormat f = av_get_pix_fmt(pf.c_str());
            if (f == AV_PIX_FMT_NONE) {
                add(Severity::Error, "E_PIXFMT_UNKNOWN", "Unknown pixel format '" + pf + "'.");
            } else if (!fmts.empty() && std::find(fmts.begin(), fmts.end(), f) == fmts.end()) {
                if (depth_of(f) > 8 && max_depth <= 8)
                    add(Severity::Error, "E_BITDEPTH", std::to_string(depth_of(f)) + "-bit output selected, but " + name + " only supports 8-bit.");
                else
                    add(Severity::Error, "E_PIXFMT_UNSUPPORTED", name + " does not accept " + pf + ". Supported: " + join_pix_fmts(fmts) + ".");
            }
            chosen_depth = depth_of(f);
        } else {
            chosen_depth = max_depth;  // auto picks the deepest the source needs; worst case 8
        }
        bool hdr = input && is_hdr_transfer(input->str("colorTransfer"));
        bool md = n.data.contains("sideData") && n.data["sideData"].contains("masteringDisplay");
        if ((hdr || md) && chosen_depth > 0 && chosen_depth <= 8)
            add(Severity::Warning, "W_HDR_8BIT", "HDR output at 8 bits will band visibly; use a 10-bit pixel format.");
        if (input && input->str("alpha") == "keep" && !any_alpha)
            add(Severity::Warning, "W_ALPHA_UNSUPPORTED", name + " cannot store alpha; transparency will be dropped.");
    } else {
        std::string sf = n.str("sampleFormat");
        if (!sf.empty() && sf != "auto") {
            AVSampleFormat f = av_get_sample_fmt(sf.c_str());
            auto fmts = supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT);
            if (f == AV_SAMPLE_FMT_NONE || (!fmts.empty() && std::find(fmts.begin(), fmts.end(), f) == fmts.end()))
                add(Severity::Error, "E_SAMPLEFMT_UNSUPPORTED", name + " does not accept sample format '" + sf + "'.");
        }
        if (n.data.contains("sampleRate") && n.data["sampleRate"].is_number_integer()) {
            int sr = n.data["sampleRate"].get<int>();
            auto rates = supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE);
            if (!rates.empty() && std::find(rates.begin(), rates.end(), sr) == rates.end())
                add(Severity::Error, "E_SAMPLERATE_UNSUPPORTED", name + " does not support " + std::to_string(sr) + " Hz.");
        }
        std::string cl = n.str("channelLayout");
        if (!cl.empty() && cl != "auto") {
            AVChannelLayout l{};
            if (av_channel_layout_from_string(&l, cl.c_str()) < 0)
                add(Severity::Error, "E_CHLAYOUT_UNKNOWN", "Unknown channel layout '" + cl + "'.");
            av_channel_layout_uninit(&l);
        }
    }
}

void check_filter(const Node& n, std::vector<Finding>& out) {
    std::string name = n.str("filter");
    const AVFilter* f = avfilter_get_by_name(name.c_str());
    if (!f) {
        out.push_back({Severity::Error, n.id, "E_FILTER_NOT_FOUND", "Filter '" + name + "' is not available in this FFmpeg."});
        return;
    }
    if (avfilter_filter_pad_count(f, 0) != 1 || avfilter_filter_pad_count(f, 1) != 1) {
        out.push_back({Severity::Error, n.id, "E_FILTER_NOT_SIMPLE", "Filter '" + name + "' needs more than one input or output; only single-input filters are supported."});
        return;
    }
    auto t = avfilter_pad_get_type(f->inputs, 0);
    if ((t == AVMEDIA_TYPE_VIDEO) != (n.media() == Media::Video))
        out.push_back({Severity::Error, n.id, "E_MEDIA_MISMATCH", "Filter '" + name + "' works on " + (t == AVMEDIA_TYPE_VIDEO ? "video" : "audio") + "."});
}

}  // namespace

std::vector<Finding> validate_scene(rk_context* ctx, const Scene& s, const rk_stream_info*, const rk_audio_info*) {
    ResolvedGraph g = resolve_graph(s);
    std::vector<Finding> out = g.findings;
    if (s.readOnly) {
        out.push_back({Severity::Error, "", "E_READ_ONLY",
                       "This scene was saved by a newer version of Reflekt (schema " + std::to_string(s.schemaVersion) + "). Update Reflekt to use it."});
        return out;
    }

    for (auto& c : g.chains) {
        for (auto* f : c.filters) check_filter(*f, out);
        check_encoder(ctx, *c.encoder, c.input, out);
    }

    for (auto& rm : g.muxers) {
        const Node& mn = *rm.muxer;
        std::string fmt = mn.str("format");
        const AVOutputFormat* of = av_guess_format(fmt.c_str(), nullptr, nullptr);
        if (!of) {
            out.push_back({Severity::Error, mn.id, "E_MUXER_NOT_FOUND", "Container format '" + fmt + "' is not available."});
            continue;
        }
        int video_streams = 0, audio_streams = 0;
        for (auto& in : rm.inputs) {
            const Node& enc = *g.chains[in.chain].encoder;
            const AVCodec* c = avcodec_find_encoder_by_name(enc.str("encoder").c_str());
            if (!c) continue;
            (c->type == AVMEDIA_TYPE_VIDEO ? video_streams : audio_streams)++;
            int q = avformat_query_codec(of, c->id, FF_COMPLIANCE_NORMAL);
            if (q == 0) {
                out.push_back({Severity::Error, mn.id, "E_CODEC_CONTAINER",
                               std::string(avcodec_get_name(c->id)) + " (" + enc.label + ") is not normally stored in " + (of->long_name ? of->long_name : fmt) + ".",
                               true});
            }
        }
        if ((fmt == "image2" || fmt == "apng" || fmt == "gif" || fmt == "webp") && (audio_streams > 0 || video_streams > 1))
            out.push_back({Severity::Error, mn.id, "E_IMAGE_STREAMS", fmt + " can hold exactly one video stream and no audio."});
        if (mn.data.contains("attachments") && !mn.data["attachments"].empty() && fmt != "matroska")
            out.push_back({Severity::Warning, mn.id, "W_ATTACHMENTS_IGNORED", "File attachments are only written to MKV; they will be ignored."});
        for (auto* o : rm.outputs) {
            if (o->type == NodeType::OutputNetwork) {
                std::string url = o->str("url");
                const char* proto = avio_find_protocol_name(url.c_str());
                if (!proto) {
                    out.push_back({Severity::Error, o->id, "E_PROTOCOL_UNAVAILABLE", "This FFmpeg build cannot open '" + url + "'."});
                    continue;
                }
                std::string pr = proto;
                if (pr.starts_with("rtmp") && fmt != "flv")
                    out.push_back({Severity::Warning, o->id, "W_NETWORK_CONTAINER", "RTMP servers expect FLV; this output uses " + fmt + "."});
                else if ((pr == "srt" || pr == "udp" || pr == "rtp") && fmt != "mpegts" && fmt != "rtp_mpegts")
                    out.push_back({Severity::Warning, o->id, "W_NETWORK_CONTAINER",
                                   pr + " carries a continuous stream; use MPEG-TS (this output uses " + fmt + ")."});
                if (!o->data.value("failExportOnError", false) && g.muxers.size() == 1 && rm.outputs.size() == 1)
                    out.push_back({Severity::Info, o->id, "I_NETWORK_ONLY",
                                   "This scene only streams. If the stream fails the export still succeeds; turn on 'Fail the export if this output fails' to be told."});
            }
        }
    }
    for (auto* p : g.postprocess) {
        std::string cmd = p->str("command");
        if (cmd.empty())
            out.push_back({Severity::Warning, p->id, "W_POSTPROCESS_EMPTY", p->label + " has no command; it does nothing."});
        else if (!is_command_trusted(ctx->store_dir, cmd, p->str("workingDir")))
            out.push_back({Severity::Warning, p->id, "W_POSTPROCESS_UNTRUSTED",
                           "This scene runs a command after export that hasn't been approved on this PC, so it will be skipped: " + cmd});
    }

    apply_overrides(s, out);
    return out;
}

// ---------------------------------------------------------------- summary

std::string scene_primary_extension(const Scene& s) {
    ResolvedGraph g = resolve_graph(s);
    for (auto& rm : g.muxers) {
        bool has_file = std::any_of(rm.outputs.begin(), rm.outputs.end(), [](auto* o) { return o->type == NodeType::OutputFile; });
        if (!has_file) continue;
        std::string fmt = rm.muxer->str("format");
        if (fmt == "image2" && !rm.inputs.empty()) {
            std::string enc = g.chains[rm.inputs[0].chain].encoder->str("encoder");
            if (enc == "mjpeg") return "jpg";
            if (enc.starts_with("libwebp")) return "webp";
            return enc.empty() ? "png" : enc;
        }
        if (fmt == "matroska") return "mkv";
        if (fmt == "mpegts") return "ts";
        if (const AVOutputFormat* of = av_guess_format(fmt.c_str(), nullptr, nullptr); of && of->extensions && *of->extensions) {
            std::string e = of->extensions;
            return e.substr(0, e.find(','));
        }
        return fmt;
    }
    return "bin";
}

// True when an 8-bit source would be encoded as 8-bit 4:2:0 (the format choice in
// export.cpp's choose_pix_fmt: an explicit format, else yuv420p/nv12 when the encoder has one).
// The encoder's frames are 4:2:0 YUV of at most max_depth bits.
bool encodes_420(const Node& enc, const AVCodec* codec, int max_depth) {
    std::string pf = enc.str("pixelFormat", "auto");
    AVPixelFormat f = AV_PIX_FMT_NONE;
    if (pf != "auto" && !pf.empty()) {
        f = av_get_pix_fmt(pf.c_str());
    } else if (codec) {
        for (auto c : supported<AVPixelFormat>(codec, AV_CODEC_CONFIG_PIX_FORMAT))
            if (c == AV_PIX_FMT_YUV420P || c == AV_PIX_FMT_NV12) { f = c; break; }
    }
    auto* d = av_pix_fmt_desc_get(f);
    return d && !(d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_ALPHA)) && d->log2_chroma_w == 1 && d->log2_chroma_h == 1 &&
           d->comp[0].depth <= max_depth;
}

std::string scene_host_hints(const Scene& s) {
    ResolvedGraph g = resolve_graph(s);
    bool video = false, audio = false, deep = false, alpha = false, all420 = true, all420_10 = true;
    std::string hdr = "none";
    json tracks = json::array();
    for (auto& c : g.chains) {
        if (c.input->type == NodeType::InputVideo) {
            video = true;
            std::string trc = c.input->str("colorTransfer");
            if (trc == "smpte2084") hdr = "pq";
            else if (trc == "arib-std-b67") hdr = "hlg";
            if (c.input->str("alpha") == "keep") alpha = true;
            const AVCodec* codec = avcodec_find_encoder_by_name(c.encoder->str("encoder").c_str());
            all420 &= encodes_420(*c.encoder, codec, 8);
            all420_10 &= encodes_420(*c.encoder, codec, 10);
            std::string pf = c.encoder->str("pixelFormat", "auto");
            if (pf != "auto" && !pf.empty()) {
                deep |= depth_of(av_get_pix_fmt(pf.c_str())) > 8;
            } else if (codec) {
                // "auto" on an encoder with no 8-bit format (e.g. ProRes) still needs deep input.
                auto fmts = supported<AVPixelFormat>(codec, AV_CODEC_CONFIG_PIX_FORMAT);
                bool any8 = false;
                for (auto f : fmts) if (!is_hwaccel(f) && depth_of(f) <= 8) any8 = true;
                deep |= !fmts.empty() && !any8;
            }
        } else {
            audio = true;
            const json& t = c.input->data.value("tracks", json("mix"));
            int want = t.is_array() && !t.empty() ? t[0].get<int>() : -1;
            if (std::find(tracks.begin(), tracks.end(), want) == tracks.end()) tracks.push_back(want);
        }
    }
    if (hdr != "none") deep = true;
    // chroma420: every video output is 8-bit 4:2:0, so the host may hand over 4:2:0 frames.
    const bool chroma420 = video && all420 && !deep && !alpha;
    // chroma420deep: every video output is 4:2:0 at 10 bits or less, SDR, and at least one is
    // deeper than 8 bits.
    const bool chroma420deep = video && all420_10 && deep && hdr == "none" && !alpha;
    json j = {{"video", {{"used", video}, {"hdr", hdr}, {"deepColor", deep}, {"alpha", alpha}, {"chroma420", chroma420}, {"chroma420deep", chroma420deep}}},
              {"audio", {{"used", audio}, {"tracks", tracks}}},
              {"extension", scene_primary_extension(s)}};
    return j.dump();
}

std::string scene_summary(const Scene& s) {
    ResolvedGraph g = resolve_graph(s);
    std::vector<std::string> parts;
    auto opt = [](const Node& n, const char* k) -> std::string {
        if (n.data.contains("options") && n.data["options"].contains(k) && n.data["options"][k].is_string()) return n.data["options"][k];
        return {};
    };
    for (auto& rm : g.muxers) {
        for (auto& in : rm.inputs) {
            const Node& e = *g.chains[in.chain].encoder;
            std::string p = e.str("encoder");
            std::string br = e.data.contains("global") ? e.data["global"].value("bitrate", "") : "";
            if (auto v = opt(e, "crf"); !v.empty()) p += " CRF " + v;
            else if (auto v2 = opt(e, "cq"); !v2.empty()) p += " CQ " + v2;
            else if (auto v3 = opt(e, "qp"); !v3.empty()) p += " QP " + v3;
            else if (auto v4 = opt(e, "profile"); !v4.empty() && p.starts_with("prores")) p += " profile " + v4;
            if (!br.empty()) p += " " + br;
            std::string pf = e.str("pixelFormat");
            if (pf.find("10") != std::string::npos) p += " 10-bit";
            else if (pf.find("12") != std::string::npos) p += " 12-bit";
            parts.push_back(p);
        }
        parts.push_back(rm.muxer->str("format"));
        break;  // primary muxer only
    }
    std::string out;
    for (auto& p : parts) out += (out.empty() ? "" : " · ") + p;
    return out.empty() ? "(incomplete scene)" : out;
}

}  // namespace rk
