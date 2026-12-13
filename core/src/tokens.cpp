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
    // Windows reads backslashes literally unless they come right before a quote; there, 2n of
    // them stand for n. So any backslash meant literally (from a value, or the template's own
    // before a value) is doubled once a real quote follows it. And no quote Reflekt adds may
    // touch another quote, or "" would read as a literal quote: next to one, Reflekt carries on
    // inside the quotes that are already there instead.
    const auto v = token_values(c);
    std::string out;
    bool in_quotes = false;     // inside a "..." the template opened
    size_t backslashes = 0;     // the template's own backslashes just written, after `literal`
    size_t literal = 0;         // backslashes meant literally, right before those
    bool closed_here = false;   // `out` ends with a quote that closed a quoted stretch
    bool skip_quote = false;    // the template's next character is a quote Reflekt already wrote
    auto trailing = [](const std::string& s) {
        const size_t last = s.find_last_not_of('\\');
        return last == std::string::npos ? s.size() : s.size() - 1 - last;
    };
    auto add_value = [&](const std::string& val) {
        out += val;
        literal = trailing(val) == val.size() ? literal + val.size() : trailing(val);
        closed_here = closed_here && val.empty();
    };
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
                    literal += backslashes;  // the template's backslashes before a value aren't before a quote
                    backslashes = 0;
                    if (!in_quotes && needs_quotes(val)) {
                        // Unquoted in the template but empty or has spaces or shell characters:
                        // quote it so it stays one argument.
                        if (closed_here) {
                            // Reopen the quotes that just closed: the backslashes before that
                            // quote were doubled for it, so halve them again.
                            out.pop_back();
                            const size_t t = trailing(out);
                            out.resize(out.size() - t / 2);
                            literal = t / 2;
                        } else {
                            out.append(literal, '\\');
                            out += '"';
                            literal = 0;
                        }
                        closed_here = false;
                        add_value(val);
                        if (j + 1 < pattern.size() && pattern[j + 1] == '"') {
                            // The template opens a quote right here: carry on inside ours.
                            in_quotes = true;
                            skip_quote = true;
                        } else {
                            out.append(literal, '\\');
                            out += '"';
                            literal = 0;
                            closed_here = true;
                        }
                    } else {
                        add_value(val);
                    }
                    i = j + 1;
                    continue;
                }
            }
        }
        if (ch == '"' && skip_quote) {
            skip_quote = false;
            ++i;
            continue;
        }
        skip_quote = false;
        closed_here = false;
        if (ch == '\\') {
            ++backslashes;
        } else {
            if (ch == '"') {
                out.insert(out.size() - backslashes, literal, '\\');
                if (backslashes % 2 == 0) {
                    in_quotes = !in_quotes;
                    closed_here = !in_quotes;
                }
            }
            backslashes = 0;
            literal = 0;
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
