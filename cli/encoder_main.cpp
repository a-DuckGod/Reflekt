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
    rkipc::FrameSlots slots;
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
                if (!slots.open(base, v.value("slots", 0u), v.value("slotBytes", (size_t)0))) {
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
            if (b.value("nullOutput", false)) d.flags = RK_EXPORT_NULL_OUTPUT;  // benchmarks (reflekt-cli --out-of-process --null)
            result = rk_export_begin(ctx, &d, &ex);
            if (result != RK_OK) error = ex ? rk_export_last_error(ex) : rk_context_last_error(ctx);
        }
    } catch (const std::exception& e) {
        result = RK_E_INVALID_ARG;
        error = std::string("the encoder process could not read the export description: ") + e.what();
    }
    rkipc::send_reply(video, result, error);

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
                if (m.channels > 0 && m.samples > 0 && p.size() == sizeof m + (size_t)m.channels * m.samples * sizeof(float)) {
                    planes.clear();
                    for (int c = 0; c < m.channels; ++c)
                        planes.push_back(reinterpret_cast<const float*>(p.data() + sizeof m) + (size_t)c * m.samples);
                    r = rk_export_push_audio(ex, 0, planes.data(), m.samples);
                }
                if (!rkipc::send_reply(audio, r, r == RK_OK ? std::string() : rk_export_last_error(ex))) break;
            }
            audio_done = true;
        });

        bool finished = false, refused = false;
        const bool copy_slots = getenv("REFLEKT_OOP_COPY") != nullptr;  // EXPERIMENT (benchmark only)
        while (rkipc::receive(video, type, payload)) {
            if (type == rkipc::Msg::PushVideo && payload.size() == sizeof(rkipc::VideoMsg)) {
                rkipc::VideoMsg m{};
                memcpy(&m, payload.data(), sizeof m);
                if (m.slot >= slots.slots() || m.planes > 4) break;
                if (refused) {  // the host learns of it from the PushError already sent; free its slots
                    slots.release(m.slot);
                    continue;
                }
                rk_video_frame f{sizeof f};
                f.pts = m.pts;
                for (uint32_t p = 0; p < m.planes; ++p) {
                    f.planes[p] = slots.slot(m.slot) + m.offsets[p];
                    f.strides[p] = m.strides[p];
                }
                const bool keep = m.shared && !copy_slots;
                if (m.shared) f.flags = RK_FRAME_SHARED_LAYOUT;
                if (keep) {  // the core reads the slot in place and gives it back when done
                    f.flags |= RK_FRAME_KEEP_REFERENCE;
                    f.release = &rkipc::FrameSlots::release_frame;
                    f.release_user = slots.release_user(m.slot);
                }
                const rk_result r = rk_export_push_video(ex, &f);
                if (!keep) slots.release(m.slot);  // copied by the core
                if (r != RK_OK) {
                    refused = true;
                    const std::string e = rk_export_last_error(ex);
                    std::vector<char> p(sizeof(int32_t) + e.size());
                    const int32_t code = r;
                    memcpy(p.data(), &code, sizeof code);
                    memcpy(p.data() + sizeof code, e.data(), e.size());
                    if (!rkipc::send(video, rkipc::Msg::PushError, p.data(), p.size())) break;
                }
            } else if (type == rkipc::Msg::Finish) {
                const rk_result r = rk_export_finish(ex);
                finished = true;
                rkipc::send_reply(video, r, r == RK_OK ? std::string() : rk_export_last_error(ex));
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
    CloseHandle(video);
    if (audio != INVALID_HANDLE_VALUE) CloseHandle(audio);
    CloseHandle(cancel);
    return result == RK_OK ? 0 : 1;
}
