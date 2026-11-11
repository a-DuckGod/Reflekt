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

// For a command line: each filled-in value stays one argument and can't change the command.
// Quotes in a value become ', a value outside the template's quotes that has spaces or
// shell characters (& | < > ^ ( ) % ! , ; =) or is empty is put in quotes, and trailing
// backslashes before a quote are doubled.
std::string expand_command_tokens(const std::string& pattern, const TokenContext& c);

// Replaces characters Windows forbids in file names (only in the file-name part).
std::string sanitize_filename(const std::string& path);

// Makes free text (a scene name) safe as one path component: separators and the other
// characters Windows forbids become '_', so the text can't add folders to a path (or, as
// ".." alone, leave one).
std::string sanitize_component(const std::string& text);

}  // namespace rk
