// Loads the FFmpeg DLLs from an explicit folder (bundled or user-chosen) and
// verifies the ABI before any FFmpeg function is called. All FFmpeg imports in
// reflekt_core are delay-loaded, so this must succeed first.
#pragma once

#include <string>

namespace rk {

struct FfmpegInfo {
    bool loaded = false;
    std::string dir;           // folder the DLLs came from (UTF-8)
    std::string version;       // av_version_info()
    std::string license;       // avcodec_license()
    std::string configuration; // avcodec_configuration()
    unsigned avcodec = 0, avformat = 0, avfilter = 0, avutil = 0, swscale = 0, swresample = 0;
    bool gpl = false;
    bool nonfree = false;
    bool privateNames = false;  // Reflekt's renamed DLLs (immune to name clashes)
};

// candidates: explicit dir (may be empty), then <module dir>/ffmpeg, then <module dir>.
// Returns empty string on success, else a user-facing error message.
std::string load_ffmpeg(const std::string& explicit_dir, FfmpegInfo& out);

// Directory containing reflekt_core (DLL or the static-linking exe).
std::wstring module_dir();

}  // namespace rk
