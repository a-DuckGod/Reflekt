#include "remote.h"

#include <reflekt/encoder_ipc.h>
#include <reflekt/product_config.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <random>
#include <vector>

namespace rfx {

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

HANDLE make_pipe(const std::wstring& name) {
    return CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr);
}

// Waits for the encoder process to open its end of `pipe`; false if it exits first or takes
// longer than 15 s. (A plain ConnectNamedPipe would wait forever for a process that never came up.)
bool wait_for_client(HANDLE pipe, HANDLE process) {
    for (int waited = 0; waited < 15000; waited += 10) {
        DWORD avail = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) break;  // fails until a client is there
        if (GetLastError() == ERROR_BROKEN_PIPE) return false;                 // it came and went
        if (WaitForSingleObject(process, 10) == WAIT_OBJECT_0) return false;
    }
    return ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
}

unsigned long long now_filetime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

}  // namespace

bool RemoteExport::wanted() {
    wchar_t v[4];
    return GetEnvironmentVariableW(L"REFLEKT_PR_OUT_OF_PROCESS", v, 4) > 0 && v[0] == L'1';
}

void RemoteExport::set_error(const std::string& e) {
    std::lock_guard lk(mu_);
    error_ = e;
}

std::string RemoteExport::last_error() {
    std::lock_guard lk(mu_);
    return error_;
}

rk_result RemoteExport::begin(const std::string& scene_json, const rk_export_desc& d, bool& started) {
    started = false;
    std::random_device rd;
    const std::wstring base = L"reflekt-enc-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(rd());
    const std::wstring exe = core_dir() + L"\\reflekt-encoder.exe";
    if (!std::filesystem::exists(exe)) {
        set_error("reflekt-encoder.exe is not in " + narrow(core_dir()));
        return RK_E_INTERNAL;
    }
    video_ = make_pipe(L"\\\\.\\pipe\\" + base + L"-v");
    audio_ = make_pipe(L"\\\\.\\pipe\\" + base + L"-a");
    cancel_ = CreateEventW(nullptr, TRUE, FALSE, (L"Local\\" + base + L"-cancel").c_str());
    if (video_ == INVALID_HANDLE_VALUE || audio_ == INVALID_HANDLE_VALUE || !cancel_) {
        set_error("could not create the channels to the encoder process (Windows error " + std::to_string(GetLastError()) + ")");
        return RK_E_INTERNAL;
    }
    if (d.video) {
        pix_ = (int)d.video->pixel_format;
        width_ = d.video->width;
        height_ = d.video->height;
        frame_bytes_ = rkipc::frame_bytes(pix_, width_, height_);
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, (DWORD)((unsigned long long)frame_bytes_ >> 32),
                                      (DWORD)frame_bytes_, (L"Local\\" + base + L"-frame").c_str());
        frame_ = mapping_ ? static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
        if (!frame_) {
            set_error("could not allocate the shared frame memory (" + std::to_string(frame_bytes_ >> 20) + " MB)");
            return RK_E_INTERNAL;
        }
    }

    std::wstring cmd = L"\"" + exe + L"\" --channel " + base;
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    // No handles are inherited (the channels are found by name), and no console window opens.
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, core_dir().c_str(), &si, &pi)) {
        set_error("could not start reflekt-encoder.exe (Windows error " + std::to_string(GetLastError()) + ")");
        return RK_E_INTERNAL;
    }
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    // If the host goes away without a word, the encoder process goes with it.
    if ((job_ = CreateJobObjectW(nullptr, nullptr)) != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(job_, process_);
    }
    if (!wait_for_client(video_, process_) || !wait_for_client(audio_, process_)) {
        set_error("reflekt-encoder.exe did not come up");
        return RK_E_INTERNAL;
    }

    json b;
    wchar_t host[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, host, MAX_PATH);
    b["host"] = narrow(std::filesystem::path(host).stem().wstring());
    b["store"] = c_.api.rk_store_dir(c_.ctx);
    b["scene"] = scene_json;
    b["output"] = d.host_output_path ? d.host_output_path : "";
    if (d.video) {
        const rk_stream_info& v = *d.video;
        b["video"] = {{"width", v.width}, {"height", v.height}, {"parNum", v.par_num}, {"parDen", v.par_den}, {"fpsNum", v.fps_num},
                      {"fpsDen", v.fps_den}, {"tbNum", v.timebase_num}, {"tbDen", v.timebase_den}, {"field", (int)v.field_order},
                      {"pix", (int)v.pixel_format}, {"range", v.color_range}, {"space", v.color_space}, {"primaries", v.color_primaries},
                      {"transfer", v.color_transfer}, {"alpha", v.has_alpha}, {"total", v.total_frames}};
    }
    if (d.audio && d.audio_count > 0) {
        const rk_audio_info& a = d.audio[0];
        b["audio"] = {{"rate", a.sample_rate}, {"channels", a.channels}, {"layout", a.channel_layout ? a.channel_layout : "stereo"}, {"track", a.track_index}};
    }
    b["chapters"] = json::array();
    for (uint32_t i = 0; i < d.chapter_count; ++i)
        b["chapters"].push_back({{"start", d.chapters[i].start_us}, {"end", d.chapters[i].end_us}, {"title", d.chapters[i].title ? d.chapters[i].title : ""}});
    output_ = widen(d.host_output_path ? d.host_output_path : "");
    started_at_ = now_filetime();
    started = true;
    const std::string text = b.dump();
    const rk_result r = round_trip(video_, (int)rkipc::Msg::Begin, text.data(), text.size());
    if (r == RK_OK) c_.log(RK_LOG_INFO, "encoding in a separate process (reflekt-encoder.exe, pid " + std::to_string(GetProcessId(process_)) + ")");
    return r;
}

rk_result RemoteExport::round_trip(void* pipe, int type, const void* payload, size_t size) {
    if (lost_) return RK_E_INTERNAL;
    rkipc::Msg reply{};
    std::vector<char> data;
    if (!rkipc::send(pipe, (rkipc::Msg)type, payload, size) || !rkipc::receive(pipe, reply, data) || reply != rkipc::Msg::Reply || data.size() < sizeof(int32_t))
        return lost();
    int32_t result = 0;
    memcpy(&result, data.data(), sizeof result);
    if (result != RK_OK) set_error(std::string(data.data() + sizeof result, data.size() - sizeof result));
    return (rk_result)result;
}

rk_result RemoteExport::lost() {
    std::lock_guard lk(mu_);
    if (lost_) return RK_E_INTERNAL;
    lost_ = true;
    DWORD code = 0;
    const bool exited = WaitForSingleObject(process_, 3000) == WAIT_OBJECT_0 && GetExitCodeProcess(process_, &code);
    char hex[16];
    snprintf(hex, sizeof hex, "0x%08lX", code);
    error_ = exited ? std::string("The encoder process stopped unexpectedly (exit code ") + hex + "). The export was not finished; " REFLEKT_PRODUCT_NAME
                          " and this application are unaffected. See the Reflekt log folder for details."
                    : "The connection to the encoder process was lost. The export was not finished.";
    // It can't clear up after itself any more: remove what it left at the host's path, if it
    // was written during this export.
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!output_.empty() && GetFileAttributesExW(output_.c_str(), GetFileExInfoStandard, &info)) {
        const unsigned long long written = ((unsigned long long)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
        if (written + 20000000ull >= started_at_ && DeleteFileW(output_.c_str())) c_.log(RK_LOG_INFO, "removed partial file " + narrow(output_));
    }
    return RK_E_INTERNAL;
}

rk_result RemoteExport::push_video(const rk_video_frame& f) {
    if (!frame_) return RK_E_INVALID_ARG;
    rkipc::VideoMsg m{};
    m.pts = f.pts;
    m.planes = (uint32_t)rkipc::plane_count(pix_);
    size_t offset = 0;
    for (uint32_t p = 0; p < m.planes; ++p) {
        const int row_bytes = rkipc::plane_row_bytes(pix_, width_, (int)p), rows = rkipc::plane_rows(pix_, height_, (int)p);
        if (!f.planes[p] || std::abs(f.strides[p]) < row_bytes) {
            set_error("Bad video frame from the host: missing plane or stride too small.");
            return RK_E_INVALID_ARG;
        }
        m.offsets[p] = (uint32_t)offset;
        m.strides[p] = row_bytes;
        // Top row first whatever the host's row order (a negative stride walks upwards).
        for (int y = 0; y < rows; ++y) memcpy(frame_ + offset + (size_t)y * row_bytes, f.planes[p] + (ptrdiff_t)y * f.strides[p], (size_t)row_bytes);
        offset += (size_t)row_bytes * rows;
    }
    return round_trip(video_, (int)rkipc::Msg::PushVideo, &m, sizeof m);
}

rk_result RemoteExport::push_audio(const float* const* planes, int channels, int samples) {
    if (!planes || channels <= 0 || samples <= 0) return RK_E_INVALID_ARG;
    std::vector<char> buf(sizeof(rkipc::AudioMsg) + (size_t)channels * samples * sizeof(float));
    const rkipc::AudioMsg m{samples, channels};
    memcpy(buf.data(), &m, sizeof m);
    for (int ch = 0; ch < channels; ++ch) memcpy(buf.data() + sizeof m + (size_t)ch * samples * sizeof(float), planes[ch], (size_t)samples * sizeof(float));
    return round_trip(audio_, (int)rkipc::Msg::PushAudio, buf.data(), buf.size());
}

void RemoteExport::cancel() {
    if (cancel_) SetEvent(cancel_);
}

rk_result RemoteExport::finish() {
    if (finished_) return RK_E_INTERNAL;
    finished_ = true;
    return round_trip(video_, (int)rkipc::Msg::Finish, nullptr, 0);
}

RemoteExport::~RemoteExport() {
    // Unfinished: cancel, then close our ends. The encoder process sees both, stops the
    // export and removes its partial files before it exits.
    if (!finished_) cancel();
    if (video_ && video_ != INVALID_HANDLE_VALUE) CloseHandle(video_);
    if (audio_ && audio_ != INVALID_HANDLE_VALUE) CloseHandle(audio_);
    if (process_) {
        if (WaitForSingleObject(process_, 15000) != WAIT_OBJECT_0) {
            c_.log(RK_LOG_WARN, "the encoder process did not exit; ending it");
            TerminateProcess(process_, 1);
        }
        CloseHandle(process_);
    }
    if (job_) CloseHandle(job_);
    if (frame_) UnmapViewOfFile(frame_);
    if (mapping_) CloseHandle(mapping_);
    if (cancel_) CloseHandle(cancel_);
}

}  // namespace rfx
