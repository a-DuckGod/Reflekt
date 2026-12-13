#include "oop_client.h"

#include <reflekt/encoder_ipc.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <vector>

using json = nlohmann::json;

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

HANDLE make_pipe(const std::wstring& name) {
    return CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr);
}

bool wait_for_client(HANDLE pipe, HANDLE process) {
    for (int waited = 0; waited < 15000; waited += 10) {
        DWORD avail = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (GetLastError() == ERROR_BROKEN_PIPE) return false;
        if (WaitForSingleObject(process, 10) == WAIT_OBJECT_0) return false;
    }
    return ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
}

using clk = std::chrono::steady_clock;

}  // namespace

rk_result OopClient::begin(const std::string& exe_dir, const std::string& store, const std::string& scene_json, const std::string& output,
                           const rk_stream_info* video, const rk_audio_info* audio, bool null_output) {
    const auto t0 = clk::now();
    std::random_device rd;
    const std::wstring base = L"reflekt-enc-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(rd());
    const std::wstring dir = widen(exe_dir), exe = dir + L"\\reflekt-encoder.exe";
    if (!std::filesystem::exists(exe)) {
        error_ = "reflekt-encoder.exe is not in " + exe_dir;
        return RK_E_INTERNAL;
    }
    video_ = make_pipe(L"\\\\.\\pipe\\" + base + L"-v");
    audio_ = make_pipe(L"\\\\.\\pipe\\" + base + L"-a");
    cancel_ = CreateEventW(nullptr, TRUE, FALSE, (L"Local\\" + base + L"-cancel").c_str());
    if (video_ == INVALID_HANDLE_VALUE || audio_ == INVALID_HANDLE_VALUE || !cancel_) {
        error_ = "could not create the channels to the encoder process";
        return RK_E_INTERNAL;
    }
    if (video) {
        pix_ = (int)video->pixel_format;
        width_ = video->width;
        height_ = video->height;
        frame_bytes_ = rkipc::frame_bytes(pix_, width_, height_);
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, (DWORD)((unsigned long long)frame_bytes_ >> 32),
                                      (DWORD)frame_bytes_, (L"Local\\" + base + L"-frame").c_str());
        frame_ = mapping_ ? static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
        if (!frame_) {
            error_ = "could not allocate the shared frame memory";
            return RK_E_INTERNAL;
        }
    }
    std::wstring cmd = L"\"" + exe + L"\" --channel " + base;
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        error_ = "could not start reflekt-encoder.exe (Windows error " + std::to_string(GetLastError()) + ")";
        return RK_E_INTERNAL;
    }
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    if ((job_ = CreateJobObjectW(nullptr, nullptr)) != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(job_, process_);
    }
    if (!wait_for_client(video_, process_) || !wait_for_client(audio_, process_)) {
        error_ = "reflekt-encoder.exe did not come up";
        return RK_E_INTERNAL;
    }
    json b;
    b["host"] = "reflekt-cli";
    b["store"] = store;
    b["scene"] = scene_json;
    b["output"] = output;
    b["nullOutput"] = null_output;
    if (video) {
        const rk_stream_info& v = *video;
        b["video"] = {{"width", v.width}, {"height", v.height}, {"parNum", v.par_num}, {"parDen", v.par_den}, {"fpsNum", v.fps_num},
                      {"fpsDen", v.fps_den}, {"tbNum", v.timebase_num}, {"tbDen", v.timebase_den}, {"field", (int)v.field_order},
                      {"pix", (int)v.pixel_format}, {"range", v.color_range}, {"space", v.color_space}, {"primaries", v.color_primaries},
                      {"transfer", v.color_transfer}, {"alpha", v.has_alpha}, {"total", v.total_frames}};
    }
    if (audio)
        b["audio"] = {{"rate", audio->sample_rate}, {"channels", audio->channels},
                      {"layout", audio->channel_layout ? audio->channel_layout : "stereo"}, {"track", audio->track_index}};
    b["chapters"] = json::array();
    const std::string text = b.dump();
    const rk_result r = round_trip(video_, (int)rkipc::Msg::Begin, text.data(), text.size());
    times.startup = std::chrono::duration<double>(clk::now() - t0).count();
    return r;
}

rk_result OopClient::round_trip(void* pipe, int type, const void* payload, size_t size) {
    if (lost_) return RK_E_INTERNAL;
    rkipc::Msg reply{};
    std::vector<char> data;
    if (!rkipc::send(pipe, (rkipc::Msg)type, payload, size) || !rkipc::receive(pipe, reply, data) || reply != rkipc::Msg::Reply ||
        data.size() < sizeof(int32_t)) {
        lost_ = true;
        error_ = "the connection to the encoder process was lost";
        return RK_E_INTERNAL;
    }
    int32_t result = 0;
    memcpy(&result, data.data(), sizeof result);
    if (result != RK_OK) error_.assign(data.data() + sizeof result, data.size() - sizeof result);
    return (rk_result)result;
}

rk_result OopClient::push_video(const rk_video_frame& f) {
    if (!frame_) return RK_E_INVALID_ARG;
    const auto t0 = clk::now();
    rkipc::VideoMsg m{};
    m.pts = f.pts;
    m.planes = (uint32_t)rkipc::plane_count(pix_);
    size_t offset = 0;
    for (uint32_t p = 0; p < m.planes; ++p) {
        const int row_bytes = rkipc::plane_row_bytes(pix_, width_, (int)p), rows = rkipc::plane_rows(pix_, height_, (int)p);
        if (!f.planes[p] || std::abs(f.strides[p]) < row_bytes) {
            error_ = "bad video frame: missing plane or stride too small";
            return RK_E_INVALID_ARG;
        }
        m.offsets[p] = (uint32_t)offset;
        m.strides[p] = row_bytes;
        for (int y = 0; y < rows; ++y) memcpy(frame_ + offset + (size_t)y * row_bytes, f.planes[p] + (ptrdiff_t)y * f.strides[p], (size_t)row_bytes);
        offset += (size_t)row_bytes * rows;
    }
    times.copy += std::chrono::duration<double>(clk::now() - t0).count();
    return round_trip(video_, (int)rkipc::Msg::PushVideo, &m, sizeof m);
}

rk_result OopClient::push_audio(const float* const* planes, int channels, int samples) {
    std::vector<char> buf(sizeof(rkipc::AudioMsg) + (size_t)channels * samples * sizeof(float));
    const rkipc::AudioMsg m{samples, channels};
    memcpy(buf.data(), &m, sizeof m);
    for (int ch = 0; ch < channels; ++ch) memcpy(buf.data() + sizeof m + (size_t)ch * samples * sizeof(float), planes[ch], (size_t)samples * sizeof(float));
    return round_trip(audio_, (int)rkipc::Msg::PushAudio, buf.data(), buf.size());
}

rk_result OopClient::finish() {
    finished_ = true;
    return round_trip(video_, (int)rkipc::Msg::Finish, nullptr, 0);
}

OopClient::~OopClient() {
    if (!finished_ && cancel_) SetEvent(cancel_);
    if (video_ && video_ != INVALID_HANDLE_VALUE) CloseHandle(video_);
    if (audio_ && audio_ != INVALID_HANDLE_VALUE) CloseHandle(audio_);
    if (process_) {
        if (WaitForSingleObject(process_, 15000) != WAIT_OBJECT_0) TerminateProcess(process_, 1);
        CloseHandle(process_);
    }
    if (job_) CloseHandle(job_);
    if (frame_) UnmapViewOfFile(frame_);
    if (mapping_) CloseHandle(mapping_);
    if (cancel_) CloseHandle(cancel_);
}
