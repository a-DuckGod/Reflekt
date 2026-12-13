// The client end of reflekt-encoder.exe, for `reflekt-cli encode --out-of-process`.
// It does what the plug-in's RemoteExport (plugin/src/remote.cpp) does, step for step:
// the same channels, the same copy of each frame into shared memory and one round trip per
// push, so the CLI can time an export in the encoder process against one in its own process
// without Premiere or its SDK. Used for benchmarks only.
#pragma once

#include <reflekt/reflekt.h>

#include <string>

struct OopTimes {
    double startup = 0;  // process start, core start-up in the encoder process, export begin
    double copy = 0;     // copying frames into the shared memory
};

class OopClient {
public:
    OopClient() = default;
    ~OopClient();
    OopClient(const OopClient&) = delete;
    OopClient& operator=(const OopClient&) = delete;

    // `store` is the store folder, `scene_json` the scene's text; `null_output` discards the output.
    rk_result begin(const std::string& exe_dir, const std::string& store, const std::string& scene_json, const std::string& output,
                    const rk_stream_info* video, const rk_audio_info* audio, bool null_output);
    rk_result push_video(const rk_video_frame& f);
    rk_result push_audio(const float* const* planes, int channels, int samples);
    rk_result finish();
    const std::string& error() const { return error_; }
    OopTimes times;

private:
    rk_result round_trip(void* pipe, int type, const void* payload, size_t size);

    void* video_ = nullptr;
    void* audio_ = nullptr;
    void* cancel_ = nullptr;
    void* mapping_ = nullptr;
    void* process_ = nullptr;
    void* job_ = nullptr;
    unsigned char* frame_ = nullptr;
    size_t frame_bytes_ = 0;
    int pix_ = 0, width_ = 0, height_ = 0;
    bool finished_ = false, lost_ = false;
    std::string error_;
};
