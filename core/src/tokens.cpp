#include "tokens.h"

#include <algorithm>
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
// 59.94, 29.97, 23.976, 30: enough digits to tell the NTSC rates apart, none trailing.
std::string fps_text(double fps) {
    if (!(fps > 0)) return "";
    std::string s = std::format("{:.3f}", fps);
    s.erase(s.find_last_not_of('0') + 1);
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::map<std::string, std::string> token_values(const TokenContext& c) {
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
        {"fps", fps_text(c.fps)},
    };
    for (auto& [k, val] : c.extra) v[k] = val;
    return v;
}

// A value placed where it'll end with a quote: its trailing backslashes are doubled, or the
// command line parser would read the last one as escaping that quote.
std::string escape_before_quote(std::string s) {
    const size_t last = s.find_last_not_of('\\');
    const size_t trailing = last == std::string::npos ? s.size() : s.size() - 1 - last;
    s.append(trailing, '\\');
    return s;
}

bool needs_quotes(const std::string& s) {
    return s.empty() || s.find_first_of(" \t&|<>^()%!,;=") != std::string::npos;
}
}  // namespace

std::string expand_tokens(const std::string& pattern, const TokenContext& c) {
    const auto v = token_values(c);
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

std::string expand_command_tokens(const std::string& pattern, const TokenContext& c) {
    const auto v = token_values(c);
    std::string out;
    bool in_quotes = false;   // inside a "..." the template opened
    size_t backslashes = 0;   // run of backslashes just before the current template character
    for (size_t i = 0; i < pattern.size();) {
        const char ch = pattern[i];
        if (ch == '{') {
            size_t j = pattern.find('}', i);
            if (j != std::string::npos) {
                auto it = v.find(pattern.substr(i + 1, j - i - 1));
                if (it != v.end()) {
                    // A value never brings its own quotes: they could close the template's and
                    // add arguments (a scene named  x" --other "y ). Paths can't contain them.
                    std::string val = it->second;
                    std::replace(val.begin(), val.end(), '"', '\'');
                    const bool quote_next = j + 1 < pattern.size() && pattern[j + 1] == '"';
                    if (in_quotes) {
                        out += quote_next ? escape_before_quote(val) : val;
                    } else if (needs_quotes(val)) {
                        // Unquoted in the template but has spaces or shell characters: one argument.
                        out += '"' + escape_before_quote(val) + '"';
                    } else {
                        out += quote_next ? escape_before_quote(val) : val;
                    }
                    backslashes = 0;
                    i = j + 1;
                    continue;
                }
            }
        }
        if (ch == '\\') {
            ++backslashes;
        } else {
            if (ch == '"' && backslashes % 2 == 0) in_quotes = !in_quotes;
            backslashes = 0;
        }
        out += ch;
        ++i;
    }
    return out;
}

namespace {
bool forbidden_in_name(char ch) {
    return ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '|' || ch == '?' || ch == '*' || (unsigned char)ch < 32;
}
}  // namespace

std::string sanitize_filename(const std::string& path) {
    // Only the last component is touched; separators and the drive colon are kept as given.
    size_t start = path.find_last_of("/\\");
    start = start == std::string::npos ? 0 : start + 1;
    std::string out = path;
    for (size_t i = start; i < out.size(); ++i)
        if (forbidden_in_name(out[i])) out[i] = '_';
    return out;
}

std::string sanitize_component(const std::string& text) {
    std::string out = text;
    for (char& ch : out)
        if (ch == '/' || ch == '\\' || forbidden_in_name(ch)) ch = '_';
    // Only dots (and spaces, which Windows drops at the end) would be "." or "..": a step out.
    if (out.find_first_not_of(". ") == std::string::npos)
        for (char& ch : out)
            if (ch == '.') ch = '_';
    return out;
}

}  // namespace rk
