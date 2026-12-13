// libFuzzer target: post-processing command lines with filled-in tokens.
//
// A post-processing step runs a command the user wrote and trusted, such as
//   "C:\Tools\notify.exe" --file "{host_path}" --scene {scene}
// The values (the scene's name, the output path) come from elsewhere: a preset downloaded
// from someone can name its scene anything. expand_command_tokens promises that each value
// stays inside the argument the template put it in, so a value can't add, remove or change
// arguments. This target checks that promise: Windows splits the expanded command line
// into arguments (the rules CommandLineToArgvW and the C runtime use), and the result must
// be the template's own arguments with the values in place (a value's " shows as ').
//
// Input: the template, then for each token a value, separated by NUL bytes.
#include "tokens.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

// Splits arguments after the program name the way the Microsoft C runtime does (2008+):
// 2n backslashes + quote = n backslashes and the quote toggles quoting; 2n+1 backslashes +
// quote = n backslashes and a literal quote; other backslashes are literal; inside quotes,
// "" is a literal quote. Spaces and tabs outside quotes end an argument.
std::vector<std::string> split_args(const std::string& s) {
    std::vector<std::string> args;
    size_t i = 0;
    const size_t n = s.size();
    while (true) {
        while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= n) break;
        std::string a;
        bool q = false;
        while (i < n) {
            const char c = s[i];
            if (!q && (c == ' ' || c == '\t')) break;
            if (c == '\\') {
                size_t b = 0;
                while (i < n && s[i] == '\\') ++b, ++i;
                if (i < n && s[i] == '"') {
                    a.append(b / 2, '\\');
                    if (b % 2) {
                        a += '"';
                        ++i;
                    }
                } else {
                    a.append(b, '\\');
                }
                continue;
            }
            if (c == '"') {
                if (q && i + 1 < n && s[i + 1] == '"') {
                    a += '"';
                    i += 2;
                    continue;
                }
                q = !q;
                ++i;
                continue;
            }
            a += c;
            ++i;
        }
        args.push_back(a);
    }
    return args;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
    return s;
}

// Values that can't be mistaken for anything: between two bytes (\x01 and \x02) that inputs
// may not use, so two markers side by side can't spell a third. Neither byte needs quoting or
// splits anything.
const char* const kMarkers[] = {"\x01" "scene" "\x02", "\x01" "ext" "\x02", "\x01" "path" "\x02", "\x01" "out" "\x02"};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::vector<std::string> parts(1);
    for (size_t i = 0; i < size; ++i) {
        if (data[i] == 0) parts.emplace_back();
        else parts.back() += (char)data[i];
    }
    parts.resize(5);
    const std::string& pattern = parts[0];
    // The marker bytes must not appear in the template or values, or the expected arguments
    // are ambiguous (the template's own quotes can piece a marker together).
    for (auto& p : parts)
        if (p.find_first_of("\x01\x02") != std::string::npos) return 0;
    // The program name is parsed with other rules (no backslash escapes): keep it fixed and
    // start the template with an argument boundary.
    const std::string tmpl = "prog.exe " + pattern;

    // {host_path} is left out: its folder and name are filled in as {host_dir} and {host_name}
    // through std::filesystem, which this check would have to repeat.
    rk::TokenContext real;
    real.scene = parts[1];
    real.ext = parts[2];
    real.extra["output_path"] = parts[3];
    real.extra["duration"] = parts[4];
    rk::TokenContext marked;
    marked.scene = kMarkers[0];
    marked.ext = kMarkers[1];
    marked.extra["output_path"] = kMarkers[2];
    marked.extra["duration"] = kMarkers[3];
    marked.now = real.now;

    const auto got = split_args(rk::expand_command_tokens(tmpl, real));
    auto want = split_args(rk::expand_command_tokens(tmpl, marked));
    const std::string values[] = {parts[1], parts[2], parts[3], parts[4]};
    for (auto& a : want)
        for (int k = 0; k < 4; ++k) {
            std::string v = values[k];
            for (char& c : v)
                if (c == '"') c = '\'';
            a = replace_all(a, kMarkers[k], v);
        }
    if (got != want) {
        fprintf(stderr, "template: [%s]\n", pattern.c_str());
        for (int k = 0; k < 4; ++k) fprintf(stderr, "value %d: [%s]\n", k, values[k].c_str());
        fprintf(stderr, "expanded: [%s]\n", rk::expand_command_tokens(tmpl, real).c_str());
        fprintf(stderr, "arguments: got %zu, want %zu\n", got.size(), want.size());
        for (size_t i = 0; i < got.size() || i < want.size(); ++i)
            fprintf(stderr, "  %zu: got [%s] want [%s]\n", i, i < got.size() ? got[i].c_str() : "-",
                    i < want.size() ? want[i].c_str() : "-");
        abort();
    }
    return 0;
}
