// Semantic validation shared by every host: the editor shows these findings on
// nodes, the plug-in refuses to export while errors remain, the CLI prints them.
#include "context.h"
#include "fallback.h"
#include "postprocess.h"
#include "trust.h"
#include "util.h"

#include <algorithm>
#include <cmath>
#include <format>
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
    if ((c->capabilities & AV_CODEC_CAP_EXPERIMENTAL) && !n.flag("allowExperimental", false))
        add(Severity::Error, "E_EXPERIMENTAL", name + " is marked experimental by FFmpeg. Turn on 'Allow experimental' to use it.");
    if (is_hw_encoder_name(name)) {
        auto p = probe_hw_encoder(ctx, name);
        // validate_scene has already swapped in another encoder where one runs (fallback.h).
        if (!p.usable) {
            std::string msg = name + " can't run on this machine: " + p.reason;
            if (!fallback_family(name).empty())
                msg += n.flag("hardwareFallback", true)
                           ? ". No other encoder for this codec runs here either."
                           : ". This node has \"hardwareFallback\": false, so no other encoder takes its place.";
            add(Severity::Error, "E_ENCODER_UNAVAILABLE", msg);
        }
    }

    // A size target ("fit in N MB") sets a rate ceiling when the export starts (export.cpp).
    if (const json* ts = n.data.contains("global") && n.data["global"].is_object() && n.data["global"].contains("targetSizeMB")
                             ? &n.data["global"]["targetSizeMB"] : nullptr;
        ts && ts->is_number()) {
        if (c->type != AVMEDIA_TYPE_VIDEO)
            add(Severity::Warning, "W_TARGET_SIZE_AUDIO", "A size target only works on a video encoder; " + name + " ignores it.");
        else if (ts->get<double>() <= 0)
            add(Severity::Error, "E_TARGET_SIZE", "The size target must be more than 0 MB.");
        else if (!can_aim_at_bitrate(c))
            add(Severity::Error, "E_TARGET_SIZE_UNSUPPORTED",
                name + " can't aim at a file size: it encodes losslessly or at a rate its profile sets. "
                       "Remove the size limit, or use an encoder that takes a bitrate, such as x264.");
        else if (const json& o = n.data.value("options", json::object()); o.is_object())
            // crf / cq stay on under the ceiling (capped quality). Any other quality setting (a
            // constant QP, AMF's QPs, QSV's ICQ, cq beside a constant QP) can't be held down, so
            // the export replaces it with a bitrate (apply_target_size).
            if (!size_target_keeps_quality(n))
                for (const char* k : {"crf", "cq", "qp", "global_quality", "qp_i", "qp_p", "qp_b", "init_qpI", "init_qpP", "init_qpB"})
                    if (o.contains(k)) {
                        add(Severity::Info, "I_TARGET_SIZE_REPLACES_QUALITY",
                            std::string("The option ") + k + " sets a fixed quality " + name +
                                " can't keep under a size limit, so the export replaces it with a bitrate that fits.");
                        break;
                    }
    }

    if (name == "libsvtav1" && size_target_mb(n) == 0 && n.data.contains("global") && n.data["global"].is_object() && n.data["global"].contains("maxrate") &&
        n.data["global"].contains("bitrate")) {
        const json& o = n.data.value("options", json::object());
        if (!o.is_object() || (!o.contains("crf") && !o.contains("qp")))
            add(Severity::Error, "E_SVTAV1_MAXRATE",
                "SVT-AV1 takes a max rate only together with crf (capped CRF), and won't start with a bitrate and a max rate. Remove the max rate, or set crf instead of the bitrate.");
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
        if (n.data.contains("sampleRate") && n.data["sampleRate"].is_number()) {
            const int sr = int_or(n.data["sampleRate"], 0);
            auto rates = supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE);
            if (sr <= 0)
                add(Severity::Error, "E_SAMPLERATE_UNSUPPORTED", "The sample rate must be a positive whole number of Hz within range.");
            else if (!rates.empty() && std::find(rates.begin(), rates.end(), sr) == rates.end())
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

// ---- setting types ----
// Scene files are shared and hand-edited, so a setting can have the wrong JSON type. A value
// the export reads strictly would stop it (an error here); the others are silently ignored
// (a warning). Either way the editor shows it before anyone exports.
enum class Want { Text, Integer, Number, Boolean, Group, TextGroup, Pair, IntegerOrText };

struct FieldRule {
    NodeType type;
    const char* path;  // inside the node's data, '.' between levels
    Want want;
    bool breaks;  // the export can't run with a wrong value
};

const FieldRule kFieldRules[] = {
    {NodeType::InputVideo, "colorRange", Want::Text, false},
    {NodeType::InputVideo, "colorSpace", Want::Text, false},
    {NodeType::InputVideo, "colorPrimaries", Want::Text, false},
    {NodeType::InputVideo, "colorTransfer", Want::Text, false},
    {NodeType::InputVideo, "alpha", Want::Text, false},
    {NodeType::InputAudio, "layout51", Want::Text, false},
    {NodeType::InputAudio, "language", Want::Text, false},
    {NodeType::InputAudio, "title", Want::Text, false},
    {NodeType::Filter, "filter", Want::Text, false},
    {NodeType::Filter, "media", Want::Text, false},
    {NodeType::Filter, "options", Want::TextGroup, false},
    {NodeType::Filter, "raw", Want::Text, false},
    {NodeType::Encoder, "encoder", Want::Text, false},
    {NodeType::Encoder, "media", Want::Text, false},
    {NodeType::Encoder, "pixelFormat", Want::Text, false},
    {NodeType::Encoder, "sampleFormat", Want::Text, false},
    {NodeType::Encoder, "sampleRate", Want::IntegerOrText, false},
    {NodeType::Encoder, "channelLayout", Want::Text, false},
    {NodeType::Encoder, "global", Want::Group, false},
    {NodeType::Encoder, "global.g", Want::Integer, true},
    {NodeType::Encoder, "global.bf", Want::Integer, true},
    {NodeType::Encoder, "global.threads", Want::Integer, true},
    {NodeType::Encoder, "global.slices", Want::Integer, true},
    {NodeType::Encoder, "global.codecTag", Want::Text, true},
    {NodeType::Encoder, "global.bitrate", Want::Text, true},
    {NodeType::Encoder, "global.maxrate", Want::Text, true},
    {NodeType::Encoder, "global.bufsize", Want::Text, true},
    {NodeType::Encoder, "global.targetSizeMB", Want::Number, true},
    {NodeType::Encoder, "global.twoPass", Want::Boolean, true},
    {NodeType::Encoder, "options", Want::TextGroup, false},
    {NodeType::Encoder, "sideData", Want::Group, true},
    {NodeType::Encoder, "sideData.masteringDisplay", Want::Group, false},
    {NodeType::Encoder, "sideData.masteringDisplay.r", Want::Pair, true},
    {NodeType::Encoder, "sideData.masteringDisplay.g", Want::Pair, true},
    {NodeType::Encoder, "sideData.masteringDisplay.b", Want::Pair, true},
    {NodeType::Encoder, "sideData.masteringDisplay.whitePoint", Want::Pair, true},
    {NodeType::Encoder, "sideData.masteringDisplay.minLuminance", Want::Number, true},
    {NodeType::Encoder, "sideData.masteringDisplay.maxLuminance", Want::Number, true},
    {NodeType::Encoder, "sideData.contentLight", Want::Group, true},
    {NodeType::Encoder, "sideData.contentLight.maxCLL", Want::Integer, true},
    {NodeType::Encoder, "sideData.contentLight.maxFALL", Want::Integer, true},
    {NodeType::Encoder, "sideData.stereo3d", Want::Text, true},
    {NodeType::Encoder, "sideData.spherical", Want::Text, true},
    {NodeType::Encoder, "allowExperimental", Want::Boolean, true},
    {NodeType::Encoder, "hardwareFallback", Want::Boolean, false},
    {NodeType::Muxer, "format", Want::Text, false},
    {NodeType::Muxer, "options", Want::TextGroup, false},
    {NodeType::Muxer, "chapters", Want::Text, false},
    {NodeType::Muxer, "metadata", Want::TextGroup, false},
    {NodeType::OutputFile, "filename", Want::Text, false},
    {NodeType::OutputNetwork, "url", Want::Text, false},
    {NodeType::OutputNetwork, "protocolOptions", Want::TextGroup, false},
    {NodeType::OutputNetwork, "failExportOnError", Want::Boolean, true},
    {NodeType::OutputNetwork, "realtime", Want::Boolean, false},
    {NodeType::PostProcess, "command", Want::Text, false},
    {NodeType::PostProcess, "workingDir", Want::Text, false},
    {NodeType::PostProcess, "waitForExit", Want::Boolean, true},
    {NodeType::PostProcess, "timeoutSeconds", Want::Integer, true},
};

const char* want_text(Want w) {
    switch (w) {
        case Want::Text: return "text (in quotes)";
        case Want::Integer: return "a whole number";
        case Want::Number: return "a number";
        case Want::Boolean: return "true or false";
        case Want::Group: return "a group of settings";
        case Want::TextGroup: return "a group of text settings";
        case Want::Pair: return "a list of two numbers";
        case Want::IntegerOrText: return "a whole number or text";
    }
    return "?";
}

std::string got_text(const json& v) {
    if (v.is_string()) return "the text " + v.dump();
    if (v.is_number() || v.is_boolean()) return v.dump();
    if (v.is_array()) return "a list";
    if (v.is_object()) return "a group of settings";
    return "null";
}

bool is_whole(const json& v) {
    return v.is_number_integer() || (v.is_number_float() && std::trunc(v.get<double>()) == v.get<double>());
}

bool matches(Want w, const json& v) {
    switch (w) {
        case Want::Text: return v.is_string();
        case Want::Integer: return is_whole(v);
        case Want::Number: return v.is_number();
        case Want::Boolean: return v.is_boolean();
        case Want::Group: case Want::TextGroup: return v.is_object();
        case Want::Pair: return v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number();
        case Want::IntegerOrText: return is_whole(v) || v.is_string();
    }
    return true;
}

// The value at a '.'-separated path, or null when it (or a level above it) isn't there.
// A level that isn't a group is reported by its own rule.
const json* find_path(const json& data, const std::string& path) {
    const json* cur = &data;
    size_t start = 0;
    while (true) {
        size_t dot = path.find('.', start);
        if (!cur->is_object()) return nullptr;
        auto it = cur->find(path.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
        if (it == cur->end()) return nullptr;
        cur = &*it;
        if (dot == std::string::npos) return cur;
        start = dot + 1;
    }
}

void check_field_types(const Node& n, std::vector<Finding>& out) {
    auto report = [&](bool breaks, const std::string& path, const std::string& want, const json& got) {
        out.push_back({breaks ? Severity::Error : Severity::Warning, n.id, breaks ? "E_FIELD_TYPE" : "W_FIELD_TYPE",
                       n.label + ": the setting '" + path + "' has the wrong type: it should be " + want + ", not " + got_text(got) +
                           (breaks ? ". The export can't run until it's corrected." : ", so it's ignored.")});
    };
    for (const auto& r : kFieldRules) {
        if (r.type != n.type) continue;
        const json* v = find_path(n.data, r.path);
        if (!v) continue;
        if (!matches(r.want, *v)) {
            report(r.breaks, r.path, want_text(r.want), *v);
        } else if (r.want == Want::TextGroup) {
            for (auto& [k, x] : v->items())
                if (!x.is_string()) report(false, std::string(r.path) + "." + k, "text (in quotes, e.g. \"18\")", x);
        }
    }
    if (n.type == NodeType::InputAudio) {
        const auto layout = n.str("layout51");
        if (!layout.empty() && layout != "5.1" && layout != "5.1(side)")
            out.push_back({Severity::Error, n.id, "E_CHLAYOUT_UNKNOWN", n.label + ": choose 5.1 or 5.1(side) for the 5.1 channel labels."});
    }
    if (n.type == NodeType::InputAudio && n.data.contains("tracks")) {
        // "mix" or a list of host track numbers; the export reads the first entry as a number.
        const json& t = n.data["tracks"];
        const auto valid_track = [](const json& x) { return int_or(x, -1) >= 0; };
        const bool ok = t == "mix" || (t.is_array() && !t.empty() && std::all_of(t.begin(), t.end(), valid_track));
        if (!ok) report(t.is_array() && !t.empty() && !valid_track(t[0]), "tracks", "\"mix\" or a list of non-negative track numbers", t);
    }
    if (n.type == NodeType::Muxer && n.data.contains("attachments")) {
        // Read (and then strictly) only by the MKV muxer.
        const bool breaks = n.str("format") == "matroska";
        const json& a = n.data["attachments"];
        if (!a.is_array() && !a.is_null()) {
            report(breaks, "attachments", "a list of files", a);
        } else if (a.is_array()) {
            for (size_t i = 0; i < a.size(); ++i) {
                const std::string at = "attachments[" + std::to_string(i) + "]";
                if (!a[i].is_object()) { report(breaks, at, "a group with a \"path\"", a[i]); continue; }
                for (const char* k : {"path", "mimeType"})
                    if (a[i].contains(k) && !a[i][k].is_string()) report(breaks, at + "." + k, want_text(Want::Text), a[i][k]);
            }
        }
    }
}

}  // namespace

std::vector<Finding> validate_scene(rk_context* ctx, const Scene& scene, const rk_stream_info*, const rk_audio_info*) {
    // A hardware encoder that can't run here is checked as the encoder that takes its place.
    Scene s = scene;
    const auto subs = apply_encoder_fallbacks(ctx, s);
    ResolvedGraph g = resolve_graph(s);
    std::vector<Finding> out = g.findings;
    for (const auto& sub : subs)
        out.push_back({Severity::Info, sub.nodeId, "I_ENCODER_FALLBACK", encoder_fallback_message(sub), false, false, sub.to});
    if (s.readOnly) {
        out.push_back({Severity::Error, "", "E_READ_ONLY",
                       "This scene was saved by a newer version of Reflekt (schema " + std::to_string(s.schemaVersion) + "). Update Reflekt to use it."});
        return out;
    }
    for (auto& n : s.nodes)
        if (n.enabled) check_field_types(n, out);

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
        // A size limit holds for the whole file, so every video stream in it shares it: one
        // without a limit of its own could take the file past it.
        const Node* limited = nullptr;
        double file_mb = 0;
        for (auto& in : rm.inputs) {
            const Node& enc = *g.chains[in.chain].encoder;
            if (const double mb = size_target_mb(enc); enc.media() == Media::Video && mb > 0 && (!limited || mb < file_mb)) {
                limited = &enc;
                file_mb = mb;
            }
        }
        if (limited)
            for (auto& in : rm.inputs) {
                const Node& enc = *g.chains[in.chain].encoder;
                if (enc.media() == Media::Video && size_target_mb(enc) <= 0)
                    out.push_back({Severity::Error, enc.id, "E_TARGET_SIZE_SHARED",
                                   enc.label + " goes into the same file as " + limited->label + ", which must stay under " + std::format("{:g}", file_mb) +
                                       " MB, but has no size limit of its own, so the file could end up larger. Give " + enc.label + " a size limit too."});
            }
        if ((fmt == "image2" || fmt == "apng" || fmt == "gif" || fmt == "webp") && (audio_streams > 0 || video_streams > 1))
            out.push_back({Severity::Error, mn.id, "E_IMAGE_STREAMS", fmt + " can hold exactly one video stream and no audio."});
        if (mn.data.contains("attachments") && !mn.data["attachments"].empty() && fmt != "matroska")
            out.push_back({Severity::Warning, mn.id, "W_ATTACHMENTS_IGNORED", "File attachments are only written to MKV; they will be ignored."});
        if (fmt == "matroska" && mn.data.contains("attachments") && mn.data["attachments"].is_array()) {
            for (auto& a : mn.data["attachments"]) {
                if (!a.is_object() || !a.contains("path") || !a["path"].is_string()) continue;  // a type finding
                const std::string path = a["path"].get<std::string>();
                if (!path.empty() && !is_destination_trusted(ctx->store_dir, "attachment", path))
                    out.push_back({Severity::Warning, mn.id, "W_ATTACHMENT_UNAPPROVED",
                                   "This scene attaches " + path + ", which hasn't been approved on this PC, so it will be left out. "
                                   "A scene from someone else could attach any of your files: approve it in Reflekt Studio only if you recognise it."});
            }
        }
        for (auto* o : rm.outputs) {
            if (o->type == NodeType::OutputFile) {
                const std::string fn = o->str("filename", "{host_path}");
                if (!is_destination_trusted(ctx->store_dir, "file", fn))
                    out.push_back({Severity::Error, o->id, "E_OUTPUT_UNAPPROVED",
                                   o->label + " writes to " + fn + ", outside the folder you export to, and that hasn't been approved on this PC. "
                                   "A scene from someone else could write anywhere: approve it in Reflekt Studio only if you recognise it."});
            }
            if (o->type == NodeType::OutputNetwork) {
                std::string url = o->str("url");
                if (!url.empty() && !is_destination_trusted(ctx->store_dir, "network", url))
                    out.push_back({Severity::Error, o->id, "E_OUTPUT_UNAPPROVED",
                                   o->label + " sends the video to " + url + ", which hasn't been approved on this PC. "
                                   "A scene from someone else could send your video anywhere: approve it in Reflekt Studio only if you recognise it."});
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
                if (network_realtime(*o)) {
                    bool has_file = false;
                    for (auto& m : g.muxers)
                        for (auto* f : m.outputs) has_file |= f->type == NodeType::OutputFile;
                    if (has_file)
                        out.push_back({Severity::Info, o->id, "I_NETWORK_REALTIME",
                                       o->label + " sends at the video's own pace, as live servers expect, so the export takes as long as the video, "
                                       "file outputs included. Turn off 'Send at real-time pace' to send as fast as it encodes."});
                }
                if (!o->flag("failExportOnError", false) && g.muxers.size() == 1 && rm.outputs.size() == 1)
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
            int want = t.is_array() && !t.empty() && t[0].is_number() ? int_or(t[0], -1) : -1;  // a wrong type is a finding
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

std::string scene_summary(const Scene& s, const std::vector<EncoderSubstitution>* subs) {
    ResolvedGraph g = resolve_graph(s);
    std::vector<std::string> parts;
    auto opt = [](const Node& n, const char* k) -> std::string {
        if (n.data.contains("options") && n.data["options"].contains(k) && n.data["options"][k].is_string()) return n.data["options"][k];
        return {};
    };
    for (auto& rm : g.muxers) {
        double limit = 0;
        for (auto& in : rm.inputs) {
            const Node& e = *g.chains[in.chain].encoder;
            std::string p = e.str("encoder");
            if (subs)
                for (const auto& sub : *subs)
                    if (sub.nodeId == e.id) p += " (instead of " + sub.from + ")";
            const json* brj = find_path(e.data, "global.bitrate");
            std::string br = brj && brj->is_string() ? brj->get<std::string>() : "";
            const double mb = e.media() == Media::Video ? size_target_mb(e) : 0;
            if (mb > 0) limit = limit > 0 ? std::min(limit, mb) : mb;
            if (mb == 0 || size_target_keeps_quality(e)) {
                if (auto v = opt(e, "crf"); !v.empty()) p += " CRF " + v;
                else if (auto v2 = opt(e, "cq"); !v2.empty()) p += " CQ " + v2;
                else if (auto v3 = opt(e, "qp"); !v3.empty()) p += " QP " + v3;
                else if (auto v5 = opt(e, "global_quality"); !v5.empty()) p += " ICQ " + v5;
                else if (auto v6 = opt(e, "qp_p"); !v6.empty()) p += " QP " + v6;
                else if (auto v4 = opt(e, "profile"); !v4.empty() && p.starts_with("prores")) p += " profile " + v4;
            }
            if (mb == 0 && !br.empty()) p += " " + br;
            std::string pf = e.str("pixelFormat");
            if (pf.find("10") != std::string::npos) p += " 10-bit";
            else if (pf.find("12") != std::string::npos) p += " 12-bit";
            parts.push_back(p);
        }
        parts.push_back(rm.muxer->str("format"));
        if (limit > 0) parts.push_back(std::format("up to {} MB", limit));
        break;  // primary muxer only
    }
    std::string out;
    for (auto& p : parts) out += (out.empty() ? "" : " · ") + p;
    return out.empty() ? "(incomplete scene)" : out;
}

}  // namespace rk
