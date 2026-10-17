// reflekt-clash-test: reproduces the M2 field failure. Another FFmpeg 8 build is
// loaded into the process FIRST (as another Premiere plug-in or a PATH entry did),
// then reflekt_core is loaded by full path and must still start and encode.
//
//   reflekt-clash-test <core dir> <foreign ffmpeg bin dir>
// Exit 0 = pass, 1 = fail, 77 = skipped (no foreign FFmpeg 8 available).
#include <reflekt/reflekt_loader.h>

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: reflekt-clash-test <core dir> <foreign ffmpeg bin dir>\n");
        return 2;
    }
    std::wstring core_dir(argv[1], argv[1] + strlen(argv[1]));
    std::wstring foreign(argv[2], argv[2] + strlen(argv[2]));

    // 1) The foreign FFmpeg goes in first, under the standard names.
    std::vector<HMODULE> foreign_mods;
    for (const wchar_t* n : {L"avutil-60.dll", L"swresample-6.dll", L"avcodec-62.dll", L"avformat-62.dll"}) {
        HMODULE m = LoadLibraryExW((foreign + L"\\" + n).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) {
            printf("SKIP: cannot load foreign %ls from %ls (error %lu)\n", n, foreign.c_str(), GetLastError());
            return 77;
        }
        foreign_mods.push_back(m);
    }
    using VerFn = unsigned (*)();
    auto fv = reinterpret_cast<VerFn>(GetProcAddress(foreign_mods[2], "avcodec_version"));
    printf("foreign avcodec %u.%u.%u loaded from %ls\n", fv() >> 16, (fv() >> 8) & 255, fv() & 255, foreign.c_str());

    // 2) Reflekt's core, exactly like Reflekt.prm loads it.
    rkload::Api api;
    if (!api.load(core_dir)) {
        printf("FAIL: %s\n", api.error.c_str());
        return 1;
    }
    rk_context_desc d{};
    d.struct_size = sizeof d;
    d.abi_version = RK_ABI_VERSION;
    d.host_name = "clash-test";
    d.log_level = RK_LOG_WARN;
    rk_context* ctx = nullptr;
    if (api.rk_context_create(&d, &ctx) != RK_OK) {
        printf("FAIL: core did not start: %s\n", ctx ? api.rk_context_last_error(ctx) : "?");
        return 1;
    }
    std::string info = api.rk_context_system_info_json(ctx);
    printf("core started; %s\n", info.substr(info.find("\"ffmpeg\""), 160).c_str());

    // 3) A real encode through the core while both FFmpegs are in the process.
    const char* scene = R"({"schemaVersion":1,"id":"00000000-0000-4000-8000-0000000000cc","name":"clash","revision":1,
      "nodes":[{"id":"v","type":"input.video","data":{}},{"id":"e","type":"encoder","data":{"encoder":"libx264","media":"video","options":{"preset":"ultrafast"}}},
               {"id":"m","type":"muxer","data":{"format":"matroska"}},{"id":"o","type":"output.file","data":{}}],
      "links":[{"from":{"node":"v","pin":"out"},"to":{"node":"e","pin":"in"}},{"from":{"node":"e","pin":"out"},"to":{"node":"m","pin":"in0"}},
               {"from":{"node":"m","pin":"out"},"to":{"node":"o","pin":"in"}}]})";
    rk_scene* sc = nullptr;
    if (api.rk_scene_load_json(ctx, scene, &sc) != RK_OK) { printf("FAIL: scene\n"); return 1; }
    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = 320; vi.height = 180; vi.par_num = vi.par_den = 1;
    vi.fps_num = 30; vi.fps_den = 1; vi.timebase_num = 1; vi.timebase_den = 30;
    vi.pixel_format = RK_PIX_BGRA8;
    rk_export_desc ed{};
    ed.struct_size = sizeof ed;
    ed.scene = sc;
    ed.video = &vi;
    ed.flags = RK_EXPORT_NULL_OUTPUT;
    rk_export* ex = nullptr;
    if (api.rk_export_begin(ctx, &ed, &ex) != RK_OK) { printf("FAIL: export_begin: %s\n", ex ? api.rk_export_last_error(ex) : api.rk_context_last_error(ctx)); return 1; }
    std::vector<uint8_t> px(320 * 180 * 4, 128);
    for (int n = 0; n < 30; ++n) {
        rk_video_frame f{};
        f.struct_size = sizeof f;
        f.pts = n;
        f.planes[0] = px.data();
        f.strides[0] = 320 * 4;
        if (api.rk_export_push_video(ex, &f) != RK_OK) { printf("FAIL: push\n"); return 1; }
    }
    rk_result r = api.rk_export_finish(ex);
    rk_progress p{sizeof p};
    api.rk_export_get_progress(ex, &p);
    api.rk_export_destroy(ex);
    api.rk_scene_destroy(sc);

    // 4) Both copies really are in the process, side by side.
    HMODULE ours = GetModuleHandleW(L"rkcodec-62.dll");
    printf("modules: foreign avcodec-62.dll %s, Reflekt rkcodec-62.dll %s\n", GetModuleHandleW(L"avcodec-62.dll") ? "loaded" : "absent",
           ours ? "loaded" : "absent");
    bool ok = r == RK_OK && p.frames_encoded == 30 && ours;
    printf("%s: encoded %lld frames with a foreign FFmpeg 8 loaded first\n", ok ? "PASS" : "FAIL", (long long)p.frames_encoded);
    api.rk_context_destroy(ctx);
    return ok ? 0 : 1;
}
