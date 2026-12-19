// Reflekt output module for After Effects: everything between AE's output-module calls
// (AEIO) and the Reflekt core that does not need Adobe's SDK. It builds on every platform,
// so GitHub's runners test it (tests/test_ae_bridge.cpp); aeio_main.cpp is only the
// thin layer that turns AE's callbacks into these calls.
//
// What AE hands an output module:
//  - frames as ARGB worlds (alpha first) of 8 bits, 16 bits (0..32768) or 32-bit float,
//    with premultiplied or straight alpha, one call per frame with a repeat count;
//  - sound as interleaved chunks (unsigned 8-bit, signed 16/32-bit or 32-bit float, mono
//    or stereo) stamped with their start time;
//  - the frame rate as a 16.16 fixed-point number and the duration as value/scale.
// The core takes BGRA (Premiere's 0..32768 scale for 16 bits) and float audio.
#pragma once

#include <reflekt/reflekt.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace rfx::ae {

// ---------------------------------------------------------------- output options

// What AE keeps with a render queue item (and in its preferences): the scene's id and a
// copy of the scene as it was picked, so a queued render encodes what the user saw even
// if the store changes later. Flattened to bytes with a fixed little-endian layout.
struct Options {
    std::string scene_id;
    std::string scene_json;
};
std::vector<uint8_t> flatten(const Options& o);
// False if the bytes are not Reflekt's options (another module's, truncated, a newer layout).
bool inflate(const void* data, size_t size, Options& out);

// ---------------------------------------------------------------- time

struct Rational {
    int32_t num = 0, den = 1;
};
// AE's 16.16 fixed-point frame rate as an exact rational: 29.97 -> 30000/1001, 25 -> 25/1.
Rational fps_from_fixed(int32_t fixed);
// Frames in a duration of value/scale seconds at fps (rounded to the nearest frame).
int64_t frames_in(int64_t value, uint32_t scale, Rational fps);
// Sample index of a time value/scale at a sample rate (rounded).
int64_t sample_at(int64_t value, uint32_t scale, double sample_rate);

// ---------------------------------------------------------------- output path

// The path AE chose with the scene's extension, which AE can't take itself (its output
// module extensions are three letters): "C:\a\comp.mp4" + "webm" -> "C:\a\comp.webm".
// A path without an extension gets one. UTF-8.
std::string with_extension(const std::string& path, const std::string& ext);

// ---------------------------------------------------------------- pixels

enum class Depth { U8, U16, F32 };
enum class AlphaMode { Premultiplied, Straight };

size_t bytes_per_pixel(Depth d);
// AE's world depth in bits per pixel (24/32 -> 8-bit, 48/64 -> 16-bit, 96/128 -> float).
Depth depth_from_bits(int bits_per_pixel);
// The output-module depth (bits per pixel) to ask AE for, for a scene's needs.
int output_depth_bits(bool deep, bool alpha);
// What to tell the user when the output module's Depth (bits per pixel, as AE reports it:
// 24/32 8-bit, 48/64 16-bit, 96/128 float; 32/64/128 with alpha) doesn't fit the scene:
// "" when it fits or AE gave no depth (0). Shown under the output module in the render queue.
std::string depth_advice(int depth_bits, bool deep, bool alpha);

// Converts one AE ARGB world to BGRA at `dst_depth`, top-down.
//  keep_alpha: the scene writes alpha, so the result carries straight alpha;
//  otherwise the picture is composited on black and alpha is opaque (as Premiere renders it).
// 16 bits use AE's and Premiere's 0..32768 scale; float values above 1 stay (superwhite).
void argb_to_bgra(const void* src, ptrdiff_t src_rowbytes, int width, int height, Depth src_depth, AlphaMode alpha,
                  bool keep_alpha, void* dst, ptrdiff_t dst_rowbytes, Depth dst_depth);

// ---------------------------------------------------------------- audio

enum class SampleFormat { U8, S16, S32, F32 };
size_t bytes_per_sample(SampleFormat f);
// Interleaved AE samples -> interleaved float (-1..1).
void audio_to_float(const void* src, SampleFormat f, size_t values, float* dst);

// ---------------------------------------------------------------- the export

// The core functions an export uses: from reflekt_core.dll in the plug-in, linked directly
// in the tests.
struct CoreFns {
    decltype(&::rk_export_begin) begin = nullptr;
    decltype(&::rk_export_push_video) push_video = nullptr;
    decltype(&::rk_export_push_audio) push_audio = nullptr;
    decltype(&::rk_export_finish) finish = nullptr;
    decltype(&::rk_export_cancel) cancel = nullptr;
    decltype(&::rk_export_last_error) last_error = nullptr;
    decltype(&::rk_export_destroy) destroy = nullptr;
    decltype(&::rk_context_last_error) context_last_error = nullptr;
};

struct ExportSpec {
    std::string path;            // UTF-8, already with the scene's extension
    bool video = true;
    int width = 0, height = 0;
    int par_num = 1, par_den = 1;
    Rational fps{30, 1};
    int64_t total_frames = -1;
    Depth depth = Depth::U8;     // what the core is given (frames of other depths are converted)
    bool alpha = false;          // the scene writes alpha
    std::string hdr = "none";    // "none" | "pq" | "hlg" (the scene's)
    bool audio = false;
    int sample_rate = 48000;
    int channels = 2;            // 1 or 2 (AE's output modules are mono or stereo)
    bool audio_from_host = true; // false: AE renders no audio but the scene needs it -> silence
};

class Export {
public:
    Export() = default;
    ~Export();  // cancels and removes partial files if finish() was not reached
    Export(const Export&) = delete;
    Export& operator=(const Export&) = delete;

    rk_result begin(const CoreFns& fns, rk_context* ctx, rk_scene* scene, const ExportSpec& spec);

    // AE's AddFrame: frame `index` (0 = first frame of the render) shown `repeat` times.
    // A gap before `index` repeats the previous frame, so the file keeps AE's timing.
    rk_result add_frame(int64_t index, int64_t repeat, const void* argb, ptrdiff_t rowbytes, int width, int height,
                        Depth depth, AlphaMode alpha);
    // AE's AddSoundChunk: `frames` sample frames (per channel) starting at `start_sample`.
    // Gaps are filled with silence; overlaps are dropped. Kept back while it runs more than
    // about a second ahead of the frames.
    rk_result add_audio(int64_t start_sample, const void* data, SampleFormat f, size_t frames);
    // Fills audio up to the end of the video (and silence for a scene that needs audio AE
    // didn't render), then flushes and closes the files.
    rk_result finish();
    void cancel();

    std::string error() const;
    int64_t frames_sent() const { return frames_sent_; }
    int64_t samples_sent() const { return samples_sent_; }
    bool started() const { return ex_ != nullptr; }

private:
    rk_result push_last(int64_t times);
    rk_result push_silence(int64_t frames);
    rk_result push_floats(const float* interleaved, int64_t frames);
    rk_result drain_audio(bool all);
    int64_t video_samples() const;  // audio sample frames that cover the video sent so far
    rk_result fail(rk_result r);

    CoreFns f_{};
    rk_export* ex_ = nullptr;
    ExportSpec spec_;
    std::vector<uint8_t> frame_;  // last converted frame (BGRA, spec_.depth)
    bool have_frame_ = false;
    std::vector<float> queued_;   // AE audio not yet given to the core (interleaved float)...
    size_t head_ = 0;             // ...from this value on
    int64_t next_index_ = 0;      // next AE frame index expected
    int64_t frames_sent_ = 0;
    int64_t samples_sent_ = 0;    // sample frames pushed (per channel)
    bool have_audio_origin_ = false;
    int64_t audio_origin_ = 0;    // AE's first chunk start: sample 0 of the file
    bool finished_ = false;
    std::string error_;
    mutable std::mutex mu_;
};

}  // namespace rfx::ae
