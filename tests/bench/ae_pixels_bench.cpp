// Times the After Effects pixel converter (plugin/ae/src/ae_bridge.cpp) against the plain one it
// replaced (tests/ae_pixels_reference.h), in turns on the same machine, and checks both give the
// same bytes. Prints a Markdown table: milliseconds per frame, best of the runs.
//
//   cl /O2 /std:c++17 /EHsc /I include tests\bench\ae_pixels_bench.cpp plugin\ae\src\ae_bridge.cpp
//   clang++ -O2 -std=c++17 -msse4.1 -I include tests/bench/ae_pixels_bench.cpp plugin/ae/src/ae_bridge.cpp
#include "../../plugin/ae/src/ae_bridge.h"
#include "../ae_pixels_reference.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace rfx::ae;

namespace {
// A rendered frame: opaque, or with a soft alpha matte (a gradient, as text or a mask edge gives).
std::vector<uint8_t> make_frame(int w, int h, Depth d, bool see_through) {
    std::vector<uint8_t> f((size_t)w * h * bytes_per_pixel(d));
    uint32_t seed = 7;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
            seed = seed * 1664525u + 1013904223u;
            const float a = see_through ? (float)((x + y) % 512) / 511.0f : 1.0f;
            const float c[3] = {a * (float)(x % 256) / 255.0f, a * (float)(y % 256) / 255.0f, a * (float)(seed >> 24) / 255.0f};
            if (d == Depth::U8) {
                uint8_t* p = &f[i * 4];
                p[0] = (uint8_t)(a * 255 + 0.5f);
                for (int k = 0; k < 3; ++k) p[1 + k] = (uint8_t)(c[k] * 255 + 0.5f);
            } else if (d == Depth::U16) {
                auto* p = reinterpret_cast<uint16_t*>(&f[i * 8]);
                p[0] = (uint16_t)(a * 32768 + 0.5f);
                for (int k = 0; k < 3; ++k) p[1 + k] = (uint16_t)(c[k] * 32768 + 0.5f);
            } else {
                auto* p = reinterpret_cast<float*>(&f[i * 16]);
                p[0] = a;
                for (int k = 0; k < 3; ++k) p[1 + k] = c[k];
            }
        }
    return f;
}
}  // namespace

int main(int argc, char** argv) {
    const int runs = argc > 1 ? std::max(1, std::atoi(argv[1])) : 15;
    struct Size { const char* name; int w, h; };
    const Size sizes[] = {{"1080p", 1920, 1080}, {"4K", 3840, 2160}};
    const struct { Depth d; const char* name; } depths[] = {{Depth::U8, "8-bit"}, {Depth::U16, "16-bit"}, {Depth::F32, "32-bit float"}};
    int mismatches = 0;
    std::printf("| Frame | Depth | Alpha out | Matte | Before (ms) | After (ms) | Faster |\n|---|---|---|---|---:|---:|---:|\n");
    for (const auto& sz : sizes)
        for (const auto& dp : depths)
            for (bool see_through : {false, true}) {
                const auto src = make_frame(sz.w, sz.h, dp.d, see_through);
                const ptrdiff_t rb = (ptrdiff_t)sz.w * (ptrdiff_t)bytes_per_pixel(dp.d);
                std::vector<uint8_t> a(src.size()), b(src.size());
                // AE hands over premultiplied pixels; "Alpha out" is whether the export keeps the alpha.
                for (bool keep : {false, true}) {
                    double before = 1e9, after = 1e9;
                    for (int r = 0; r < runs; ++r) {
                        auto t0 = std::chrono::steady_clock::now();
                        ref::argb_to_bgra(src.data(), rb, sz.w, sz.h, dp.d, AlphaMode::Premultiplied, keep, a.data(), rb, dp.d);
                        auto t1 = std::chrono::steady_clock::now();
                        argb_to_bgra(src.data(), rb, sz.w, sz.h, dp.d, AlphaMode::Premultiplied, keep, b.data(), rb, dp.d);
                        auto t2 = std::chrono::steady_clock::now();
                        before = std::min(before, std::chrono::duration<double, std::milli>(t1 - t0).count());
                        after = std::min(after, std::chrono::duration<double, std::milli>(t2 - t1).count());
                    }
                    const bool same = a == b;
                    mismatches += !same;
                    std::printf("| %s | %s | %s | %s | %.2f | %.2f | %.1fx%s |\n", sz.name, dp.name, keep ? "kept" : "on black",
                                see_through ? "soft" : "opaque", before, after, before / after, same ? "" : " (DIFFERENT BYTES)");
                }
            }
    if (mismatches) std::printf("\n%d cases gave different bytes.\n", mismatches);
    return mismatches ? 1 : 0;
}
