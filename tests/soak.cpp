// M5 leak/soak check: repeats exports, transcodes and scene work many times in one
// process (as Premiere/AME do over a day) and samples private memory, handles and
// threads. After a warm-up the numbers must stay flat.
//   reflekt-soak [iterations=300]
#include "helpers.h"

// The shared test helpers use doctest's assertion types; no test runner here.
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <windows.h>
#include <malloc.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

using namespace th;
namespace fs = std::filesystem;

namespace {

struct Sample {
    double privateMB;
    DWORD handles;
    DWORD threads;
};

Sample sample() {
    PROCESS_MEMORY_COUNTERS_EX pmc{sizeof pmc};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc);
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    DWORD threads = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te{sizeof te};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == GetCurrentProcessId()) ++threads;
    CloseHandle(snap);
    return {pmc.PrivateUsage / (1024.0 * 1024.0), handles, threads};
}

}  // namespace

int main(int argc, char** argv) {
    const int iterations = argc > 1 ? atoi(argv[1]) : 300;
    // A small source for the transcode path.
    auto src = out_path("soak-src.mkv");
    run("\"" REFLEKT_FFMPEG_EXE "\" -v error -y -f lavfi -i testsrc2=size=320x180:rate=30 -f lavfi -i sine -t 1 -c:v ffv1 -c:a flac \"" + src + "\"");

    const json scenes[] = {
        simple_scene("libx264", {{"options", {{"preset", "ultrafast"}}}}, "matroska", "aac"),
        simple_scene("prores_ks", {{"options", {{"profile", "3"}}}}, "mov", "pcm_s24le"),
        simple_scene("libx265", {{"options", {{"preset", "ultrafast"}}}}, "mp4", "aac"),
    };
    std::vector<Sample> samples;
    printf("iter  private MB  handles  threads\n");
    int failures = 0;
    for (int i = 0; i <= iterations; ++i) {
        const json& j = scenes[i % 3];
        EncodeOpts o;
        o.frames = 30;
        o.cancel_after = (i % 7 == 6) ? 10 : -1;  // every 7th export is cancelled mid-way
        auto r = encode(j, out_path("soak-out." + std::string(i % 3 == 1 ? "mov" : i % 3 == 2 ? "mp4" : "mkv")), o);
        if (o.cancel_after < 0 && r.finish != RK_OK) { ++failures; fprintf(stderr, "export %d failed: %s\n", i, r.error.c_str()); }

        // Transcode path
        rk_scene* s = nullptr;
        rk_scene_load_json(ctx(), scenes[0].dump().c_str(), &s);
        auto tout = out_path("soak-transcode.mkv");
        rk_transcode_desc d{sizeof d};
        d.scene = s;
        d.input_path = src.c_str();
        d.output_path = tout.c_str();
        rk_transcode* t = nullptr;
        if (rk_transcode_start(ctx(), &d, &t) == RK_OK) {
            if (rk_transcode_wait(t) != RK_OK) ++failures;
            rk_transcode_destroy(t);
        }
        // Scene + validation + probe work (the plug-in does this on every UI refresh).
        rk_scene_validate_json(s, nullptr, nullptr);
        rk_scene_summary(s);
        rk_scene_host_hints_json(s);
        rk_media_probe_json(ctx(), src.c_str());
        rk_scene_destroy(s);

        if (i % 10 == 0) {
            _heapmin();
            Sample x = sample();
            samples.push_back(x);
            printf("%4d  %10.1f  %7lu  %7lu\n", i, x.privateMB, x.handles, x.threads);
            fflush(stdout);
        }
    }
    // Heaps and the x264/x265 allocators take ~150 iterations to settle, and heap trims
    // make single samples jump by ~10 MB. Compare the median of the third quarter against
    // the median of the last quarter: a real leak raises the whole window.
    auto medianMB = [&](size_t lo, size_t hi) {
        std::vector<double> v;
        v.reserve(hi - lo);
        for (size_t k = lo; k < hi; ++k) v.push_back(samples[k].privateMB);
        std::sort(v.begin(), v.end());
        const size_t m = v.size();
        return m % 2 ? v[m / 2] : (v[m / 2 - 1] + v[m / 2]) / 2.0;
    };
    const size_t n = samples.size(), q3 = n / 2, q4 = (3 * n) / 4;
    const double growMB = (q3 < q4 && q4 < n)
                              ? (medianMB(q4, n) - medianMB(q3, q4))
                              : (samples.back().privateMB - samples[q3].privateMB);
    // Handle and thread counts are exact, so endpoints are fine for them.
    const Sample& a = samples[q3];
    const Sample& b = samples.back();
    const long growH = long(b.handles) - long(a.handles);
    const long growT = long(b.threads) - long(a.threads);
    const char* env = std::getenv("REFLEKT_SOAK_MAX_GROW_MB");
    const double parsed = env ? std::atof(env) : 0.0;
    const double maxGrowMB = parsed > 0.0 ? parsed : 10.0;
    printf("second half: private %+.1f MB (median, limit %.0f), handles %+ld, threads %+ld over %d iterations; %d failures\n",
           growMB, maxGrowMB, growH, growT, iterations / 2, failures);
    const bool ok = growMB < maxGrowMB && growH < 20 && growT <= 2 && failures == 0;
    printf("%s\n", ok ? "SOAK OK" : "SOAK FAILED");
    return ok ? 0 : 1;
}
