// reflekt-encoder.exe: the Reflekt core in a process of its own, driven by a host plug-in
// over the channels in <reflekt/encoder_ipc.h>. Started by the plug-in, never by hand:
//   reflekt-encoder.exe --channel <base>
// It ends when the export does, or when the plug-in's end of the pipe closes (the host
// was closed or crashed): then the export is cancelled and its partial files removed.
#include <reflekt/encoder_ipc.h>
#include <reflekt/reflekt.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <string>
#include <thread>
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

HANDLE open_pipe(const std::wstring& name) {
    for (int attempt = 0; attempt < 50; ++attempt) {
        HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
        if (GetLastError() != ERROR_PIPE_BUSY && GetLastError() != ERROR_FILE_NOT_FOUND) break;
        WaitNamedPipeW(name.c_str(), 200);
        Sleep(20);
    }
    return INVALID_HANDLE_VALUE;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // A crash here must end quietly: the plug-in reports it. No error dialog on the user's desktop.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    std::wstring base;
    for (int i = 1; i + 1 < argc; ++i)
        if (wcscmp(argv[i], L"--channel") == 0) base = argv[i + 1];
    if (base.empty()) {
        fputs("reflekt-encoder is started by the Reflekt exporter plug-in, not by hand.\n", stderr);
        return 2;
    }
    HANDLE video = open_pipe(L"\\\\.\\pipe\\" + base + L"-v"), audio = open_pipe(L"\\\\.\\pipe\\" + base + L"-a");
    HANDLE cancel = OpenEventW(SYNCHRONIZE, FALSE, (L"Local\\" + base + L"-cancel").c_str());
    if (video == INVALID_HANDLE_VALUE || audio == INVALID_HANDLE_VALUE || !cancel) return 3;

    rkipc::Msg type{};
    std::vector<char> payload;
    if (!rkipc::receive(video, type, payload) || type != rkipc::Msg::Begin) return 4;

    rk_context* ctx = nullptr;
    rk_scene* scene = nullptr;
    rk_export* ex = nullptr;
    rk_result result = RK_E_INTERNAL;
    std::string error;
    rk_stream_info vi{sizeof vi};
    rk_audio_info ai{sizeof ai};
    std::string layout, output, host, store;
    std::vector<rk_chapter> chapters;
    std::vector<std::string> titles;
    HANDLE mapping = nullptr;
    const uint8_t* frame_mem = nullptr;
    size_t frame_mem_size = 0;
    bool has_video = false, has_audio = false;
    try {
        const json b = json::parse(payload.begin(), payload.end());
        host = b.value("host", "host") + " (encoder process)";
        store = b.value("store", "");
        output = b.value("output", "");
        rk_context_desc cd{};
        cd.struct_size = sizeof cd;
        cd.abi_version = RK_ABI_VERSION;
        cd.host_name = host.c_str();
        cd.store_dir = store.empty() ? nullptr : store.c_str();
        cd.log_level = RK_LOG_INFO;
        cd.log_to_file = 1;
        cd.log_retention_days = 14;
        result = rk_context_create(&cd, &ctx);
        if (result != RK_OK) error = ctx ? rk_context_last_error(ctx) : "cannot start the Reflekt core";
        if (result == RK_OK) {
            result = rk_scene_load_json(ctx, b.value("scene", "").c_str(), &scene);
            if (result != RK_OK) error = rk_context_last_error(ctx);
        }
        if (result == RK_OK) {
            if (b.contains("video") && b["video"].is_object()) {
                const json& v = b["video"];
                has_video = true;
                vi.width = v.value("width", 0);
                vi.height = v.value("height", 0);
                vi.par_num = v.value("parNum", 1);
                vi.par_den = v.value("parDen", 1);
                vi.fps_num = v.value("fpsNum", 0);
                vi.fps_den = v.value("fpsDen", 1);
                vi.timebase_num = v.value("tbNum", 0);
                vi.timebase_den = v.value("tbDen", 0);
                vi.field_order = (rk_field_order)v.value("field", 0);
                vi.pixel_format = (rk_pixel_format)v.value("pix", 0);
                vi.color_range = v.value("range", 0);
                vi.color_space = v.value("space", 0);
                vi.color_primaries = v.value("primaries", 0);
                vi.color_transfer = v.value("transfer", 0);
                vi.has_alpha = v.value("alpha", 0);
                vi.total_frames = v.value("total", (int64_t)-1);
                mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, (L"Local\\" + base + L"-frame").c_str());
                frame_mem_size = rkipc::frame_bytes((int)vi.pixel_format, vi.width, vi.height);
                if (mapping && frame_mem_size)
                    frame_mem = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, frame_mem_size));
                if (!frame_mem) {
                    result = RK_E_INTERNAL;
                    error = "the encoder process could not open the shared frame memory";
                }
            }
            if (b.contains("audio") && b["audio"].is_object()) {
                const json& a = b["audio"];
                has_audio = true;
                layout = a.value("layout", "stereo");
                ai.sample_rate = a.value("rate", 48000);
                ai.channels = a.value("channels", 2);
                ai.channel_layout = layout.c_str();
                ai.planar_float = 1;
                ai.track_index = a.value("track", -1);
            }
            for (const json& c : b.value("chapters", json::array())) titles.push_back(c.value("title", ""));
            size_t i = 0;
            for (const json& c : b.value("chapters", json::array())) {
                rk_chapter ch{sizeof ch};
                ch.start_us = c.value("start", (int64_t)0);
                ch.end_us = c.value("end", (int64_t)0);
                ch.title = titles[i++].c_str();
                chapters.push_back(ch);
            }
        }
        if (result == RK_OK) {
            rk_export_desc d{sizeof d};
            d.scene = scene;
            d.host_output_path = output.c_str();
            d.video = has_video ? &vi : nullptr;
            d.audio = has_audio ? &ai : nullptr;
            d.audio_count = has_audio ? 1 : 0;
            d.chapters = chapters.data();
            d.chapter_count = (uint32_t)chapters.size();
            result = rk_export_begin(ctx, &d, &ex);
            if (result != RK_OK) error = ex ? rk_export_last_error(ex) : rk_context_last_error(ctx);
        }
    } catch (const std::exception& e) {
        result = RK_E_INVALID_ARG;
        error = std::string("the encoder process could not read the export description: ") + e.what();
    }
    rkipc::send_reply(video, result, error);

    auto export_err = [&] {
        const char* e = ex ? rk_export_last_error(ex) : nullptr;
        return e ? std::string(e) : std::string();
    };
    std::atomic<bool> done{false};
    if (result == RK_OK) {
        // Cancel arrives as an event, so it gets through while a push is waiting for queue room.
        std::thread cancel_watch([&] {
            while (!done) {
                if (WaitForSingleObject(cancel, 100) == WAIT_OBJECT_0) {
                    rk_export_cancel(ex);
                    return;
                }
            }
        });
        std::atomic<bool> audio_done{false};
        std::thread audio_thread([&] {
            rkipc::Msg t{};
            std::vector<char> p;
            std::vector<const float*> planes;
            while (rkipc::receive(audio, t, p)) {
                if (t != rkipc::Msg::PushAudio || p.size() < sizeof(rkipc::AudioMsg)) break;
                rkipc::AudioMsg m{};
                memcpy(&m, p.data(), sizeof m);
                rk_result r = RK_E_INVALID_ARG;
                if (has_audio && m.channels == ai.channels && m.channels > 0 && m.samples > 0 &&
                    p.size() == sizeof m + (size_t)m.channels * m.samples * sizeof(float)) {
                    planes.clear();
                    for (int c = 0; c < m.channels; ++c)
                        planes.push_back(reinterpret_cast<const float*>(p.data() + sizeof m) + (size_t)c * m.samples);
                    r = rk_export_push_audio(ex, 0, planes.data(), m.samples);
                }
                if (!rkipc::send_reply(audio, r, r == RK_OK ? std::string() : export_err())) break;
            }
            audio_done = true;
        });

        bool finished = false;
        while (rkipc::receive(video, type, payload)) {
            if (type == rkipc::Msg::PushVideo && payload.size() == sizeof(rkipc::VideoMsg)) {
                rkipc::VideoMsg m{};
                memcpy(&m, payload.data(), sizeof m);
                rk_result r = RK_E_INVALID_ARG;
                const int expected_planes = rkipc::plane_count((int)vi.pixel_format);
                bool valid = has_video && frame_mem && m.planes == (uint32_t)expected_planes && m.planes <= 4;
                rk_video_frame f{sizeof f};
                f.pts = m.pts;
                for (uint32_t p = 0; valid && p < m.planes; ++p) {
                    const int row_bytes = rkipc::plane_row_bytes((int)vi.pixel_format, vi.width, (int)p);
                    const int rows = rkipc::plane_rows((int)vi.pixel_format, vi.height, (int)p);
                    if (m.strides[p] < row_bytes || m.offsets[p] > frame_mem_size ||
                        (size_t)m.strides[p] * (size_t)rows > frame_mem_size - m.offsets[p]) {
                        valid = false;
                        break;
                    }
                    f.planes[p] = frame_mem + m.offsets[p];
                    f.strides[p] = m.strides[p];
                }
                if (valid) r = rk_export_push_video(ex, &f);
                if (!rkipc::send_reply(video, r, r == RK_OK ? std::string() : export_err())) break;
            } else if (type == rkipc::Msg::Finish) {
                const rk_result r = rk_export_finish(ex);
                finished = true;
                rkipc::send_reply(video, r, r == RK_OK ? std::string() : export_err());
                break;
            } else {
                break;
            }
        }
        if (!finished) rk_export_cancel(ex);  // the host went away, or cancelled without finishing
        done = true;
        while (!audio_done) {  // it is waiting for the next message: end that read
            CancelIoEx(audio, nullptr);
            Sleep(10);
        }
        audio_thread.join();
        cancel_watch.join();
    }
    rk_export_destroy(ex);  // removes partial files unless the export finished
    rk_scene_destroy(scene);
    rk_context_destroy(ctx);
    if (frame_mem) UnmapViewOfFile(frame_mem);
    if (mapping) CloseHandle(mapping);
    CloseHandle(video);
    if (audio != INVALID_HANDLE_VALUE) CloseHandle(audio);
    CloseHandle(cancel);
    return result == RK_OK ? 0 : 1;
}
