// An export that runs in reflekt-encoder.exe instead of inside the host
// (REFLEKT_PR_OUT_OF_PROCESS=1). See <reflekt/encoder_ipc.h> for the channels.
// The calls mirror the core's rk_export_* functions and block the same way.
#pragma once

#include "host.h"

#include <mutex>
#include <string>

namespace rfx {

class RemoteExport {
public:
    static bool wanted();

    explicit RemoteExport(Core& core) : c_(core) {}
    ~RemoteExport();  // cancels an unfinished export; the encoder process removes its partial files
    RemoteExport(const RemoteExport&) = delete;
    RemoteExport& operator=(const RemoteExport&) = delete;

    // Starts the encoder process and the export in it. `started` is false when the process
    // itself could not be started or reached (the caller can then encode inside the host);
    // otherwise the result is the core's, with its message in last_error().
    rk_result begin(const std::string& scene_json, const rk_export_desc& d, bool& started);
    rk_result push_video(const rk_video_frame& f);
    rk_result push_audio(const float* const* planes, int channels, int samples);
    void cancel();
    rk_result finish();
    std::string last_error();

private:
    rk_result round_trip(void* pipe, int type, const void* payload, size_t size);
    rk_result lost();  // the encoder process is gone: say so, and clear up after it
    void set_error(const std::string& e);

    Core& c_;
    void* video_ = nullptr;    // HANDLEs (windows.h stays out of this header)
    void* audio_ = nullptr;
    void* cancel_ = nullptr;
    void* mapping_ = nullptr;
    void* process_ = nullptr;
    void* job_ = nullptr;
    unsigned char* frame_ = nullptr;
    size_t frame_bytes_ = 0;
    int pix_ = 0, width_ = 0, height_ = 0;
    std::wstring output_;      // the host's output path, removed if the process dies mid-export
    unsigned long long started_at_ = 0;
    bool finished_ = false, lost_ = false;
    std::mutex mu_;
    std::string error_;
};

}  // namespace rfx
