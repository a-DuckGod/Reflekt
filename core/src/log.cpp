#include "log.h"

#include "util.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <shared_mutex>
#include <vector>

extern "C" {
#include <libavutil/log.h>
}

namespace rk {

namespace {
thread_local rk_phase t_phase = RK_PHASE_PRE_INIT;
thread_local std::string* t_capture = nullptr;
// The logger FFmpeg's callback writes to, and every logger that installed the hook (newest
// last). Callbacks hold the lock shared while they use the logger, so a context can't be
// destroyed under a callback that is writing to it.
std::shared_mutex g_hook_mu;
Logger* g_ffmpeg_logger = nullptr;
std::vector<Logger*> g_hook_loggers;

std::string timestamp(bool for_filename) {
    auto now = std::chrono::system_clock::now();
    auto local = std::chrono::zoned_time{std::chrono::current_zone(), now};
    if (for_filename)
        return std::format("{:%Y%m%d-%H%M%S}", std::chrono::zoned_time{std::chrono::current_zone(), std::chrono::floor<std::chrono::seconds>(now)});
    return std::format("{:%Y-%m-%d %H:%M:%S}", std::chrono::floor<std::chrono::milliseconds>(local.get_local_time()));
}

void ffmpeg_log_cb(void* avcl, int level, const char* fmt, va_list vl) {
    if (level > AV_LOG_VERBOSE) return;
    std::shared_lock hook(g_hook_mu);
    Logger* lg = g_ffmpeg_logger;
    if (!lg && !t_capture) return;
    static thread_local int print_prefix = 1;
    char line[2048];
    av_log_format_line2(avcl, level, fmt, vl, line, sizeof line, &print_prefix);
    std::string_view s(line);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.remove_suffix(1);
    if (s.empty()) return;
    if (t_capture && level <= AV_LOG_INFO) {
        t_capture->append(s);
        t_capture->push_back('\n');
    }
    if (!lg) return;
    rk_log_level l = level <= AV_LOG_ERROR ? RK_LOG_ERROR
                   : level <= AV_LOG_WARNING ? RK_LOG_WARN
                   : level <= AV_LOG_INFO ? RK_LOG_DEBUG
                                          : RK_LOG_TRACE;
    // While a hardware encoder is test-opened (FfmpegCapture), its complaints are the
    // expected answer to "is this usable here?", not errors; the probe logs its own result.
    if (t_capture && l < RK_LOG_DEBUG) l = RK_LOG_DEBUG;
    if (l > lg->level()) return;
    lg->write(l, Logger::current_phase(), std::string("[ffmpeg] ").append(s));
}
}  // namespace

const char* phase_name(rk_phase p) {
    switch (p) {
        case RK_PHASE_PRE_INIT: return "PRE-INIT";
        case RK_PHASE_INIT: return "INIT";
        case RK_PHASE_PRE_OPEN: return "PRE-OPEN";
        case RK_PHASE_OPEN: return "OPEN";
        case RK_PHASE_ENCODE: return "ENCODE";
        case RK_PHASE_PRE_CLOSE: return "PRE-CLOSE";
        case RK_PHASE_CLOSE: return "CLOSE";
    }
    return "?";
}

const char* level_name(rk_log_level l) {
    switch (l) {
        case RK_LOG_ERROR: return "ERROR";
        case RK_LOG_WARN: return "WARN";
        case RK_LOG_INFO: return "INFO";
        case RK_LOG_DEBUG: return "DEBUG";
        case RK_LOG_TRACE: return "TRACE";
    }
    return "?";
}

rk_phase Logger::current_phase() { return t_phase; }
void Logger::set_current_phase(rk_phase p) { t_phase = p; }

void Logger::configure(rk_log_level level, rk_log_fn fn, void* user) {
    std::lock_guard lk(mu_);
    level_ = level;
    fn_ = fn;
    user_ = user;
}

void Logger::open_file(const std::filesystem::path& dir, const std::string& prefix, int retention_days) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (retention_days > 0) {
        auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * retention_days);
        for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (e.is_regular_file() && e.path().extension() == ".log" && e.last_write_time(ec) < cutoff)
                std::filesystem::remove(e.path(), ec);
        }
    }
    std::lock_guard lk(mu_);
    file_path_ = dir / (prefix + "-" + timestamp(true) + ".log");
#ifdef _WIN32
    file_ = _wfopen(file_path_.c_str(), L"wb");
#else
    file_ = fopen(file_path_.c_str(), "wb");
#endif
}

Logger::~Logger() {
    {
        std::unique_lock hook(g_hook_mu);  // waits for callbacks still writing here
        std::erase(g_hook_loggers, this);
        if (g_ffmpeg_logger == this) g_ffmpeg_logger = g_hook_loggers.empty() ? nullptr : g_hook_loggers.back();
    }
    if (file_) fclose(file_);
}

void Logger::write(rk_log_level level, rk_phase phase, std::string_view msg) {
    if (level > level_) return;
    std::lock_guard lk(mu_);
    if (file_) {
        auto line = std::format("{} {:<5} {:<9} {}\n", timestamp(false), level_name(level), phase_name(phase), msg);
        fwrite(line.data(), 1, line.size(), file_);
        fflush(file_);
    }
    if (fn_) {
        std::string copy(msg);
        fn_(user_, level, phase, copy.c_str());
    }
}

void Logger::install_ffmpeg_hook() {
    {
        std::unique_lock hook(g_hook_mu);
        std::erase(g_hook_loggers, this);
        g_hook_loggers.push_back(this);
        g_ffmpeg_logger = this;
    }
    av_log_set_level(level_ >= RK_LOG_DEBUG ? AV_LOG_VERBOSE : AV_LOG_INFO);
    av_log_set_callback(ffmpeg_log_cb);
}

FfmpegCapture::FfmpegCapture() { t_capture = new std::string(); }
FfmpegCapture::~FfmpegCapture() {
    delete t_capture;
    t_capture = nullptr;
}
std::string FfmpegCapture::text() const { return t_capture ? *t_capture : std::string(); }

// ---- string helpers (declared in util.h) ----
#ifdef _WIN32
std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring long_path(const std::wstring& path) {
    if (path.size() < 240 || path.starts_with(L"\\\\?\\")) return path;  // 248 is the lowest Win32 limit (folders)
    // The prefix turns off Windows' own clean-up, so the path has to be absolute and
    // normalised first (no "..", no forward slashes).
    std::wstring full(path.size() + 64, L'\0');
    for (;;) {
        const DWORD n = GetFullPathNameW(path.c_str(), (DWORD)full.size(), full.data(), nullptr);
        if (n == 0) return path;
        if (n < full.size()) {
            full.resize(n);
            break;
        }
        full.resize(n + 1);
    }
    if (full.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + full.substr(2);  // \\server\share\...
    return L"\\\\?\\" + full;
}
#else
// POSIX (the sanitizer builds): wchar_t is UTF-32 there. Invalid bytes become U+FFFD.
std::wstring widen(std::string_view s) {
    std::wstring w;
    w.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (len == 0 || i + len > s.size()) {
            w += L'\uFFFD';
            ++i;
            continue;
        }
        char32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k < len; ++k) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        w += (wchar_t)cp;
        i += len;
    }
    return w;
}

std::string narrow(std::wstring_view w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t wc : w) {
        const auto cp = (char32_t)wc;
        if (cp < 0x80) s += (char)cp;
        else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
        else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    }
    return s;
}

std::wstring long_path(const std::wstring& path) { return path; }  // no MAX_PATH here
#endif

}  // namespace rk
