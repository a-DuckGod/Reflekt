// libFuzzer target: a scene (preset) file, as Premiere, Studio and Transcode read one.
// Presets are shared as files, so anything in one must fail cleanly: no crash, no memory
// error, no hang. Each input is loaded, and if it loads, written back out, validated
// against a 1080p60 host with stereo sound, summarised and asked for its host hints.
// The JSON the core writes back must load again (round trip).
#include <reflekt/reflekt.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {
rk_context* make_context() {
    static std::string store = (std::filesystem::temp_directory_path() / "reflekt-fuzz-store").string();
    rk_context_desc d{};
    d.struct_size = sizeof d;
    d.abi_version = RK_ABI_VERSION;
    d.host_name = "reflekt-fuzz";
    d.store_dir = store.c_str();
    d.log_level = RK_LOG_ERROR;
    rk_context* c = nullptr;
    if (rk_context_create(&d, &c) != RK_OK) {
        fprintf(stderr, "FFmpeg could not be loaded: %s\n", c ? rk_context_last_error(c) : "?");
        abort();
    }
    return c;
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static rk_context* ctx = make_context();
    const std::string text(reinterpret_cast<const char*>(data), size);  // stops at a NUL, like a C string would
    rk_scene* s = nullptr;
    if (rk_scene_load_json(ctx, text.c_str(), &s) != RK_OK || !s) {
        rk_scene_destroy(s);
        return 0;
    }
    const std::string out = rk_scene_to_json(s);

    rk_stream_info v{};
    v.struct_size = sizeof v;
    v.width = 1920;
    v.height = 1080;
    v.par_num = v.par_den = 1;
    v.fps_num = 60;
    v.fps_den = 1;
    v.timebase_num = 1;
    v.timebase_den = 60;
    v.pixel_format = RK_PIX_BGRA8;
    v.total_frames = 600;
    rk_audio_info a{sizeof(rk_audio_info), 48000, 2, "stereo", 1, -1};
    rk_scene_validate_json(s, &v, &a);
    rk_scene_validate_json(s, nullptr, nullptr);
    rk_scene_summary(s);
    rk_scene_primary_extension(s);
    rk_scene_host_hints_json(s);
    rk_scene_destroy(s);

    // What the core writes back is what Studio saves: it has to load again.
    rk_scene* again = nullptr;
    if (rk_scene_load_json(ctx, out.c_str(), &again) != RK_OK) {
        fprintf(stderr, "round trip failed: %s\n--- written back ---\n%s\n", rk_context_last_error(ctx), out.c_str());
        abort();
    }
    rk_scene_destroy(again);
    return 0;
}
