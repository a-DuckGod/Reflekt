// Filename / command token expansion: {host_path} {scene} {iso_datetime} ...
#pragma once

#include <chrono>
#include <map>
#include <string>

namespace rk {

struct TokenContext {
    std::string host_path;  // full path chosen by the host (may be empty)
    std::string scene;
    std::string ext;        // without dot
    int width = 0, height = 0;
    double fps = 0;
    std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    std::map<std::string, std::string> extra;  // e.g. output_path, duration (post-processing)
};

// Unknown tokens are left untouched so a typo is visible in the result.
std::string expand_tokens(const std::string& pattern, const TokenContext& c);

// Replaces characters Windows forbids in file names (only in the file-name part).
std::string sanitize_filename(const std::string& path);

}  // namespace rk
