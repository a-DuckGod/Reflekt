#include "tokens.h"

#include <filesystem>
#include <format>

namespace rk {

namespace {
std::string u8(const std::filesystem::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
std::filesystem::path from_u8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
}  // namespace

std::string expand_tokens(const std::string& pattern, const TokenContext& c) {
    auto hp = from_u8(c.host_path);
    auto local = std::chrono::zoned_time{std::chrono::current_zone(), std::chrono::floor<std::chrono::seconds>(c.now)};
    std::map<std::string, std::string> v = {
        {"host_path", c.host_path},
        {"host_dir", u8(hp.parent_path())},
        {"host_name", u8(hp.stem())},
        {"scene", c.scene},
        {"ext", c.ext},
        {"date", std::format("{:%Y-%m-%d}", local)},
        {"time", std::format("{:%H-%M-%S}", local)},
        {"iso_datetime", std::format("{:%Y%m%dT%H%M%S}", local)},
        {"width", std::to_string(c.width)},
        {"height", std::to_string(c.height)},
        {"fps", c.fps > 0 ? std::format("{:.3g}", c.fps) : ""},
    };
    for (auto& [k, val] : c.extra) v[k] = val;

    std::string out;
    for (size_t i = 0; i < pattern.size();) {
        if (pattern[i] == '{') {
            size_t j = pattern.find('}', i);
            if (j != std::string::npos) {
                auto it = v.find(pattern.substr(i + 1, j - i - 1));
                if (it != v.end()) {
                    out += it->second;
                    i = j + 1;
                    continue;
                }
            }
        }
        out += pattern[i++];
    }
    return out;
}

std::string sanitize_filename(const std::string& path) {
    // Only the last component is touched; separators and the drive colon are kept as given.
    size_t start = path.find_last_of("/\\");
    start = start == std::string::npos ? 0 : start + 1;
    std::string out = path;
    for (size_t i = start; i < out.size(); ++i) {
        char& ch = out[i];
        if (ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '|' || ch == '?' || ch == '*' || (unsigned char)ch < 32) ch = '_';
    }
    return out;
}

}  // namespace rk
