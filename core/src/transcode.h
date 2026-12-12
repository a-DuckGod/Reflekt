// Reflekt Transcode engine: decode a media file and run it through the same
// export pipeline Premiere uses (scene filters, encoders, muxers, outputs,
// post-processing). Decoded frames enter the filter graph in their own pixel
// format, so a 10-bit 4:2:2 source stays 10-bit 4:2:2 until the scene says
// otherwise.
#pragma once

#include "context.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

struct rk_transcode {
    rk_context* ctx = nullptr;
    rk_scene scene;  // private copy: the caller may destroy theirs
    std::string input, output;
    uint32_t flags = 0;

    std::thread worker;
    std::atomic<bool> cancel{false};
    std::atomic<int> state{RK_TRANSCODE_RUNNING};
    std::atomic<double> fraction{0};
    std::atomic<int64_t> frames{0};
    std::atomic<double> fps{0};
    std::atomic<int64_t> bytes{0};
    std::atomic<int> pass{1}, passes{1};  // two-pass size limits: see rk_transcode_status
    std::atomic<int> gpu_decode{0};       // 1 while the video decodes on the GPU
    std::string pass_dir;                 // UTF-8 folder for the encoders' statistics files
    std::mutex mu;
    std::string error, error_out;
    rk_result result = RK_OK;
};

namespace rk {
// JSON description of a media file, or "" with err set.
std::string media_probe_json(const std::string& path, std::string& err);
rk_result transcode_start(rk_context* ctx, const rk_transcode_desc* d, rk_transcode** out);
}  // namespace rk
