// Encoder fallback (see fallback.h). The settings follow Reflekt Studio's Quick mode
// (studio/src/QuickGen.cpp), so a swapped encoder is set up the way Quick mode would set it.
#include "fallback.h"

#include "context.h"

#include <algorithm>
#include <cctype>
#include <cmath>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
}

namespace rk {

namespace {

const char* const kVendors[] = {"_nvenc", "_amf", "_qsv", "_mf"};

std::string vendor_of(const std::string& enc) {
    for (const char* v : kVendors)
        if (enc.ends_with(v)) return v;
    return {};
}

std::string software_for(const std::string& family) {
    if (family == "h264") return "libx264";
    if (family == "hevc") return "libx265";
    if (family == "av1") return "libsvtav1";
    return {};
}

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string text(const json& obj, const char* key) {
    if (!obj.is_object()) return {};
    auto it = obj.find(key);
    return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::optional<double> number(const json& obj, const char* key) {
    const std::string t = text(obj, key);
    if (t.empty()) return std::nullopt;
    try {
        size_t used = 0;
        double v = std::stod(t, &used);
        if (used == 0 || !std::isfinite(v)) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

std::string num_text(double v, int lo, int hi) { return std::to_string(std::clamp((int)std::lround(v), lo, hi)); }

// What the source encoder was asked to do, in encoder-neutral terms.
struct Intent {
    enum class Rc { Quality, Bitrate, Cbr } rc = Rc::Quality;
    // Constant quality, lower = better: the H.264/HEVC CQ/CRF scale (0-51) for those two,
    // the AV1 CQ/CRF scale (0-63, as av1_nvenc's cq and SVT-AV1's crf) for AV1.
    double q = 0;
    int speed = 50;  // 0 fastest .. 100 slowest (smallest file), as Quick mode's slider
    int depth = 0;   // 8 or 10; 0 when the scene leaves the pixel format to Reflekt
};

int nvenc_speed(const std::string& preset) {
    const std::string p = lower(preset);
    if (p.size() == 2 && p[0] == 'p' && p[1] >= '1' && p[1] <= '7') return (p[1] - '1') * 100 / 6;
    if (p == "slow" || p == "hq" || p == "bd" || p == "llhq") return 83;
    if (p == "fast" || p == "hp" || p == "ll" || p == "llhp") return 17;
    return 50;  // medium, default, unset
}

int named_speed(const std::string& preset) {
    static const char* names[] = {"veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
    for (int i = 0; i < 7; ++i)
        if (lower(preset) == names[i]) return i * 100 / 6;
    return 50;
}

int amf_speed(const std::string& quality) {
    const std::string q = lower(quality);
    if (q == "speed") return 17;
    if (q == "quality" || q == "high_quality") return 83;
    return 50;
}

Intent read_intent(const json& data, const std::string& from, const std::string& family) {
    Intent in;
    const bool av1 = family == "av1";
    in.q = av1 ? 30 : 23;  // the encoders' own middle ground when nothing says otherwise
    const json o = data.value("options", json::object());
    const json g = data.value("global", json::object());
    const bool has_bitrate = !text(g, "bitrate").empty();
    const std::string vendor = vendor_of(from);
    const std::string rc = lower(text(o, "rc"));
    bool asked_quality = false;  // the scene names a quality, not just the encoder's default
    auto quality = [&](double v) { in.rc = Intent::Rc::Quality; in.q = v; asked_quality = true; };
    auto by_rate = [&] { in.rc = has_bitrate ? Intent::Rc::Bitrate : Intent::Rc::Quality; };
    if (vendor == "_nvenc") {
        in.speed = nvenc_speed(text(o, "preset"));
        if (rc == "cbr" || rc == "cbr_hq" || rc == "cbr_ld_hq") in.rc = Intent::Rc::Cbr;
        else if (auto cq = number(o, "cq"); cq && *cq > 0) quality(*cq);
        else if (auto qp = number(o, "qp"); rc == "constqp" && qp) quality(av1 ? *qp / 4 : *qp);
        else by_rate();
    } else if (vendor == "_amf") {
        in.speed = amf_speed(text(o, "quality").empty() ? text(o, "preset") : text(o, "quality"));
        auto qi = number(o, "qp_i"), qpp = number(o, "qp_p");
        if (rc == "cbr" || rc == "hqcbr") in.rc = Intent::Rc::Cbr;
        else if (rc == "cqp" && (qi || qpp)) quality((qi && qpp ? (*qi + *qpp) / 2 : qi ? *qi + 1 : *qpp - 1) / (av1 ? 4.0 : 1.0));
        else by_rate();
    } else if (vendor == "_qsv") {
        in.speed = named_speed(text(o, "preset"));
        if (auto gq = number(o, "global_quality"); gq && *gq > 0) quality(av1 ? *gq * 63 / 51 : *gq);
        else if (has_bitrate && text(g, "maxrate") == text(g, "bitrate")) in.rc = Intent::Rc::Cbr;
        else by_rate();
    } else {
        by_rate();  // Media Foundation: its own rate names; the bitrate says enough
    }
    // A size limit sets a rate ceiling when the export starts (export.cpp): constant quality
    // stays constant quality under it, anything else becomes a bitrate encode.
    if (g.is_object() && g.contains("targetSizeMB") && g["targetSizeMB"].is_number() && !asked_quality) in.rc = Intent::Rc::Bitrate;

    const std::string pf = data.value("pixelFormat", std::string("auto"));
    if (const AVPixFmtDescriptor* d = pf != "auto" && !pf.empty() ? av_pix_fmt_desc_get(av_get_pix_fmt(pf.c_str())) : nullptr)
        in.depth = d->comp[0].depth > 8 ? 10 : 8;
    else if (lower(text(o, "profile")).find("10") != std::string::npos)
        in.depth = 10;
    return in;
}

// 4:2:0 YUV at 8 or 10 bits: the formats a swap may change between encoders.
bool is_plain_420(const std::string& pf) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(av_get_pix_fmt(pf.c_str()));
    return d && !(d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_HWACCEL)) && d->log2_chroma_w == 1 &&
           d->log2_chroma_h == 1 && d->comp[0].depth <= 10;
}

}  // namespace

std::string fallback_family(const std::string& encoder) {
    if (vendor_of(encoder).empty()) return {};
    for (const char* f : {"h264", "hevc", "av1"})
        if (encoder.starts_with(std::string(f) + "_")) return f;
    return {};
}

std::vector<std::string> fallback_candidates(const std::string& encoder) {
    const std::string family = fallback_family(encoder);
    if (family.empty()) return {};
    std::vector<std::string> out;
    for (const char* v : {"_nvenc", "_amf", "_qsv"})
        if (family + v != encoder) out.push_back(family + v);
    out.push_back(software_for(family));
    return out;
}

std::optional<std::string> pick_fallback(const std::string& encoder, const std::function<bool(const std::string&)>& usable) {
    for (const auto& c : fallback_candidates(encoder))
        if (usable(c)) return c;
    return std::nullopt;
}

json translate_encoder_data(const json& data, const std::string& from, const std::string& to) {
    const std::string family = fallback_family(from);
    const bool av1 = family == "av1", h264 = family == "h264", hevc = family == "hevc";
    const Intent in = read_intent(data, from, family);
    const bool nv = to.ends_with("_nvenc"), amf = to.ends_with("_amf"), qsv = to.ends_with("_qsv");
    const bool svt = to == "libsvtav1", x26x = to == "libx264" || to == "libx265";
    const bool gpu = nv || amf || qsv;

    json out = data;
    out["encoder"] = to;
    json g = data.value("global", json::object());
    if (!g.is_object()) g = json::object();
    json o = json::object();

    // ---- pixel format: the same bit depth in the form the new encoder takes ----
    const std::string pf = data.value("pixelFormat", std::string("auto"));
    if (pf.empty() || pf == "auto" || is_plain_420(pf)) {
        if (in.depth == 10) out["pixelFormat"] = gpu ? "p010le" : "yuv420p10le";
        else if (in.depth == 8) out["pixelFormat"] = qsv ? "nv12" : "yuv420p";  // QSV takes no planar YUV
    }

    // ---- speed ----
    if (nv) {
        o["preset"] = "p" + std::to_string(1 + (int)std::lround(in.speed * 0.06));
        o["tune"] = "hq";
    } else if (amf) {
        o["usage"] = "transcoding";
        o["quality"] = in.speed < 34 ? "speed" : in.speed < 67 ? "balanced" : "quality";
    } else if (qsv) {
        static const char* names[] = {"veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
        o["preset"] = names[std::clamp((int)std::lround(in.speed * 0.06), 0, 6)];
    } else if (x26x) {
        // A stand-in for a graphics card: no slower than medium, which a GPU preset's speed
        // would otherwise ask for (x265 "slower" runs at a few frames a second at 4K).
        o["preset"] = in.speed >= 60 ? "medium" : in.speed >= 30 ? "fast" : "veryfast";
    } else if (svt) {
        o["preset"] = in.speed >= 60 ? "7" : in.speed >= 30 ? "8" : "10";
    }

    // ---- rate control ----
    const double q = in.q;
    switch (in.rc) {
    case Intent::Rc::Quality:
        if (nv) {
            o["rc"] = "vbr";
            o["cq"] = num_text(q, 1, av1 ? 63 : 51);
            o["spatial-aq"] = "1";
            o["temporal-aq"] = "1";
        } else if (amf) {
            // AV1 AMF takes its QP on the 0-255 AV1 scale: about four steps per CRF step.
            o["rc"] = "cqp";
            o["qp_i"] = av1 ? num_text(q * 4 - 4, 0, 255) : num_text(q - 1, 0, 51);
            o["qp_p"] = av1 ? num_text(q * 4 + 4, 0, 255) : num_text(q + 1, 0, 51);
            if (h264) o["qp_b"] = num_text(q + 3, 0, 51);  // hevc_amf and av1_amf have no B-frame QP
        } else if (qsv) {
            o["global_quality"] = av1 ? num_text(q * 51 / 63, 1, 51) : num_text(q, 1, 51);
            g.erase("maxrate");  // QSV leaves ICQ for a bitrate mode as soon as a max rate is set
            g.erase("bufsize");
        } else if (x26x) {
            o["crf"] = num_text(q + (to == "libx265" ? 2 : 0), 0, 51);
        } else if (svt) {
            o["crf"] = num_text(q, 1, 63);  // with a max rate this is SVT-AV1's capped CRF
        }
        break;
    case Intent::Rc::Bitrate:
        if (nv) o["rc"] = "vbr";
        if (amf) o["rc"] = "vbr_peak";
        break;
    case Intent::Rc::Cbr:
        if (nv) o["rc"] = "cbr";
        if (amf) o["rc"] = "cbr";
        break;
    }
    // SVT-AV1 refuses a max rate outside CRF mode, and builds its own B-frame hierarchy.
    if (svt) {
        g.erase("bf");
        if (in.rc != Intent::Rc::Quality) g.erase("maxrate");
    }

    // ---- profile: the encoders pick the right one for software; the GPUs are told ----
    if (gpu && !av1) {
        if (hevc) o["profile"] = in.depth == 10 ? "main10" : "main";
        else if (h264 && in.depth != 10) o["profile"] = "high";
    }

    if (g.empty()) out.erase("global");
    else out["global"] = g;
    out["options"] = o;
    return out;
}

std::string encoder_fallback_message(const EncoderSubstitution& sub) {
    const std::string family = fallback_family(sub.from);
    const std::string codec = family == "h264" ? "H.264" : family == "hevc" ? "HEVC" : "AV1";
    const std::string who = sub.to.ends_with("_nvenc") ? "the NVIDIA graphics card"
                          : sub.to.ends_with("_amf")   ? "the AMD graphics card"
                          : sub.to.ends_with("_qsv")   ? "Intel Quick Sync"
                                                       : "the processor";
    std::string why = sub.reason.empty() ? std::string() : " (" + sub.reason + ")";
    return sub.from + " can't run on this PC" + why + ", so " + sub.to + " on " + who +
           " makes the video instead. It is still " + codec + " in the same file format; quality and speed are set to match.";
}

std::vector<EncoderSubstitution> apply_encoder_fallbacks(rk_context* ctx, Scene& s) {
    std::vector<EncoderSubstitution> subs;
    if (s.readOnly) return subs;
    auto runs_here = [ctx](const std::string& name) {
        const AVCodec* c = avcodec_find_encoder_by_name(name.c_str());
        if (!c || (c->capabilities & AV_CODEC_CAP_EXPERIMENTAL)) return false;
        return !is_hw_encoder_name(name) || probe_hw_encoder(ctx, name).usable;
    };
    for (auto& n : s.nodes) {
        if (n.type != NodeType::Encoder || !n.enabled) continue;
        const std::string from = n.str("encoder");
        if (fallback_family(from).empty() || !n.flag("hardwareFallback", true)) continue;
        if (!avcodec_find_encoder_by_name(from.c_str())) continue;  // not in this FFmpeg: validation says so
        const auto probe = probe_hw_encoder(ctx, from);
        if (probe.usable) continue;
        json translated;
        auto pick = pick_fallback(from, [&](const std::string& cand) {
            if (!runs_here(cand)) return false;
            translated = translate_encoder_data(n.data, from, cand);
            // The new encoder must take the pixel format (a 4:4:4 NVENC scene can't go to Quick Sync).
            const std::string pf = translated.value("pixelFormat", std::string("auto"));
            if (pf.empty() || pf == "auto") return true;
            const AVCodec* c = avcodec_find_encoder_by_name(cand.c_str());
            const AVPixelFormat want = av_get_pix_fmt(pf.c_str());
            const void* p = nullptr;
            int count = 0;
            if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_PIX_FORMAT, 0, &p, &count) < 0 || !p) return true;
            auto* fmts = static_cast<const AVPixelFormat*>(p);
            return std::find(fmts, fmts + count, want) != fmts + count;
        });
        if (!pick) continue;
        if (n.label == from) n.label = *pick;
        n.data = translated;
        if (s.doc.contains("nodes") && s.doc["nodes"].is_array())
            for (auto& dn : s.doc["nodes"])
                if (dn.is_object() && dn.value("id", "") == n.id) {
                    dn["data"] = n.data;
                    if (dn.value("label", "") == from) dn["label"] = n.label;
                }
        subs.push_back({n.id, from, *pick, probe.reason});
    }
    return subs;
}

}  // namespace rk
