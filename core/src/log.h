// Phase-aware logger. One per rk_context; FFmpeg's own av_log output is routed
// here too (tagged with the phase of the thread that produced it).
#pragma once

#include <reflekt/reflekt.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>

namespace rk {

const char* phase_name(rk_phase p);
const char* level_name(rk_log_level l);

class Logger {
public:
    void configure(rk_log_level level, rk_log_fn fn, void* user);
    // Opens <dir>/<prefix>-<timestamp>.log and prunes old *.log files in dir.
    void open_file(const std::filesystem::path& dir, const std::string& prefix, int retention_days);
    ~Logger();

    void write(rk_log_level level, rk_phase phase, std::string_view msg);
    template <class... A>
    void log(rk_log_level level, std::format_string<A...> fmt, A&&... args) {
        if (level > level_) return;
        write(level, current_phase(), std::format(fmt, std::forward<A>(args)...));
    }
    rk_log_level level() const { return level_; }
    std::filesystem::path file_path() const { return file_path_; }

    static rk_phase current_phase();
    static void set_current_phase(rk_phase p);

    // Routes av_log into this logger (process-wide; the newest open context's logger wins, and
    // when it closes the hook goes back to the previous one that is still open).
    void install_ffmpeg_hook();

private:
    std::mutex mu_;
    std::atomic<rk_log_level> level_{RK_LOG_INFO};  // read without the lock on every log call
    rk_log_fn fn_ = nullptr;
    void* user_ = nullptr;
    FILE* file_ = nullptr;
    std::filesystem::path file_path_;
};

// RAII: sets the phase for this thread's log lines.
struct PhaseScope {
    explicit PhaseScope(rk_phase p) : prev_(Logger::current_phase()) { Logger::set_current_phase(p); }
    ~PhaseScope() { Logger::set_current_phase(prev_); }
    rk_phase prev_;
};

// Captures FFmpeg log lines emitted on the current thread (used by HW probing to
// report *why* an encoder is unusable).
struct FfmpegCapture {
    FfmpegCapture();
    ~FfmpegCapture();
    std::string text() const;
};

}  // namespace rk
