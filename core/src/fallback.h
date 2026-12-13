// Encoder fallback: a scene made for one graphics card still exports on a PC with another.
// When a hardware video encoder can't run here (h264_nvenc on an AMD or Intel PC, av1_nvenc on
// an RTX 30), the same codec on another vendor's encoder takes its place, or the processor's
// encoder when no graphics card can do it: NVENC -> AMF -> Quick Sync -> x264/x265/SVT-AV1.
// The codec (H.264, HEVC, AV1) and the container never change, only the encoder that makes it.
// The scene file itself is left as it is; hosts see the swap as an I_ENCODER_FALLBACK finding,
// in the summary and in the export log. An encoder node with "hardwareFallback": false opts out.
#pragma once

#include "scene.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

struct rk_context;

namespace rk {

struct EncoderSubstitution {
    std::string nodeId;
    std::string from, to;
    std::string reason;  // why `from` can't run here
};

// The codec family a hardware video encoder makes ("h264", "hevc", "av1"), or "" when it isn't
// one Reflekt can stand in for.
std::string fallback_family(const std::string& encoder);

// Stand-ins for a hardware encoder, best first: the other vendors' encoders for the same
// codec, then the processor's. Empty for anything else (software encoders, other codecs).
std::vector<std::string> fallback_candidates(const std::string& encoder);

// The first candidate usable(name) accepts.
std::optional<std::string> pick_fallback(const std::string& encoder, const std::function<bool(const std::string&)>& usable);

// Encoder node data for `to` that asks for what `data` asked of `from`: the same kind of rate
// control (constant quality on the matching scale, an average bitrate, or CBR), a similar
// speed, and the same bit depth. Settings only one encoder knows are dropped; the rest
// (keyframe interval, rates, size limit, HDR side data, ...) carry over.
json translate_encoder_data(const json& data, const std::string& from, const std::string& to);

// One plain sentence for the finding and the log: what was swapped for what, and why.
std::string encoder_fallback_message(const EncoderSubstitution& sub);

// Swaps every active encoder in `s` whose hardware encoder can't run on this PC, unless the
// node opts out. Only swaps to an encoder that runs here and takes the translated pixel format.
std::vector<EncoderSubstitution> apply_encoder_fallbacks(rk_context* ctx, Scene& s);

}  // namespace rk
