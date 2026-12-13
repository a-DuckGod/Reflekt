// Internal definitions of the opaque C handles.
#pragma once

#include "ffload.h"
#include "log.h"
#include "scene.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

struct AVCodec;

struct rk_context {
    std::string host_name;
    std::filesystem::path store_dir;
    rk::Logger log;
    rk::FfmpegInfo ffmpeg;

    std::mutex mu;
    std::string caps_json;

    // What a call hands back through the C ABI (strings, and the reason it failed) is kept per
    // calling thread: hosts share one context between threads (Reflekt Transcode probes many
    // files at once on a pool), and one thread's call must not replace another's answer.
    struct Returned {
        std::string scratch;     // backing storage for strings returned through the C ABI
        std::string last_error;  // rk_context_last_error
    };
    Returned& returned();  // the calling thread's
    const uint64_t serial = next_serial();

    struct HwProbe { bool usable = false; std::string reason; };
    std::map<std::string, HwProbe> hw_probe;  // encoder name -> result (cached per process)

private:
    static uint64_t next_serial() {
        static std::atomic<uint64_t> n{0};
        return ++n;
    }
};

// One slot per context the thread has called, freed when the thread ends. Keyed by a serial
// number rather than the address, so a new context at a freed one's address starts empty.
inline rk_context::Returned& rk_context::returned() {
    thread_local std::unordered_map<uint64_t, Returned> mine;
    return mine[serial];
}

struct rk_scene {
    rk_context* ctx = nullptr;
    rk::Scene scene;
    std::string json_out, findings_out, summary_out, ext_out, hints_out;
};

namespace rk {

// Live-opens a hardware encoder once and caches the answer (thread-safe).
rk_context::HwProbe probe_hw_encoder(rk_context* ctx, const std::string& name);
bool is_hw_encoder_name(const std::string& name);
// Whether a video encoder can be held to an average bitrate, which a size limit needs.
bool can_aim_at_bitrate(const AVCodec* codec);

// Full semantic validation (needs FFmpeg): structural + codec/muxer/pixfmt rules.
std::vector<Finding> validate_scene(rk_context* ctx, const Scene& s, const rk_stream_info* video,
                                    const rk_audio_info* audio);

struct EncoderSubstitution;
// subs (from apply_encoder_fallbacks) marks a swapped encoder: "hevc_amf (instead of hevc_nvenc) ...".
std::string scene_summary(const Scene& s, const std::vector<EncoderSubstitution>* subs = nullptr);
std::string scene_primary_extension(const Scene& s);
std::string scene_host_hints(const Scene& s);

std::string capabilities_json(rk_context* ctx, bool force);
std::string system_info_json(rk_context* ctx);

}  // namespace rk
