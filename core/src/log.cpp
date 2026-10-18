#include "log.h"

#include "util.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdarg>

extern "C" {
#include <libavutil/log.h>
}

namespace rk {

namespace {
thread_local rk_phase t_phase = RK_PHASE_PRE_INIT;
thread_local std::string* t_capture = nullptr;
std::atomic<Logger*> g_ffmpeg_logger{nullptr};

std::string timestamp(bool for_filename) {
    auto now = std::chrono::system_clock::now();
    auto local = std::chrono::zoned_time{std::chrono::current_zone(), now};
    if (for_filename)
        return std::format("{:%Y%m%d-%H%M%S}", std::chrono::zoned_time{std::chrono::current_zone(), std::chrono::floor<std::chrono::seconds>(now)});
    return std::format("{:%Y-%m-%d %H:%M:%S}", std::chrono::floor<std::chrono::milliseconds>(local.get_local_time()));
}

void ffmpeg_log_cb(void* avcl, int level, const char* fmt, va_list vl) {
    Logger* lg = g_ffmpeg_logger.load();
    if (!lg && !t_capture) return;
    if (level > AV_LOG_VERBOSE) return;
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
    file_ = _wfopen(file_path_.c_str(), L"wb");
}

Logger::~Logger() {
    Logger* self = this;
    g_ffmpeg_logger.compare_exchange_strong(self, nullptr);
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
    g_ffmpeg_logger.store(this);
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

}  // namespace rk
