// The After Effects pixel converter (rfx::ae::argb_to_bgra) as it was before its fast paths: one
// plain formula per channel. The test checks the fast paths give the same bytes for every input,
// and tests/bench/ae_pixels_bench.cpp times the two against each other.
#pragma once

#include "../plugin/ae/src/ae_bridge.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace rfx::ae::ref {

template <class T, uint32_t Max>
inline void convert_int(const uint8_t* src, ptrdiff_t src_rb, int w, int h, AlphaMode mode, bool keep_alpha, uint8_t* dst,
                        ptrdiff_t dst_rb) {
    for (int y = 0; y < h; ++y) {
        auto* s = reinterpret_cast<const T*>(src + y * src_rb);
        auto* d = reinterpret_cast<T*>(dst + y * dst_rb);
        for (int x = 0; x < w; ++x, s += 4, d += 4) {
            uint32_t a = std::min<uint32_t>(s[0], Max), r = s[1], g = s[2], b = s[3];
            if (keep_alpha) {
                if (mode == AlphaMode::Premultiplied) {
                    if (a == 0) {
                        r = g = b = 0;
                    } else if (a < Max) {
                        r = std::min<uint32_t>(Max, (r * Max + a / 2) / a);
                        g = std::min<uint32_t>(Max, (g * Max + a / 2) / a);
                        b = std::min<uint32_t>(Max, (b * Max + a / 2) / a);
                    }
                }
            } else {
                if (mode == AlphaMode::Straight && a < Max) {
                    r = (r * a + Max / 2) / Max;
                    g = (g * a + Max / 2) / Max;
                    b = (b * a + Max / 2) / Max;
                }
                a = Max;
            }
            d[0] = (T)b;
            d[1] = (T)g;
            d[2] = (T)r;
            d[3] = (T)a;
        }
    }
}
inline float load(const uint8_t* p, Depth d, int i) {
    switch (d) {
        case Depth::U8: return p[i] / 255.0f;
        case Depth::U16: return reinterpret_cast<const uint16_t*>(p)[i] / 32768.0f;
        default: return reinterpret_cast<const float*>(p)[i];
    }
}
inline void store(uint8_t* p, Depth d, int i, float v) {
    switch (d) {
        case Depth::U8: p[i] = (uint8_t)(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); break;
        case Depth::U16: reinterpret_cast<uint16_t*>(p)[i] = (uint16_t)(std::clamp(v, 0.0f, 1.0f) * 32768.0f + 0.5f); break;
        default: reinterpret_cast<float*>(p)[i] = v; break;
    }
}
inline void argb_to_bgra(const void* src, ptrdiff_t src_rb, int w, int h, Depth sd, AlphaMode mode, bool keep_alpha, void* dst,
                         ptrdiff_t dst_rb, Depth dd) {
    auto* s8 = static_cast<const uint8_t*>(src);
    auto* d8 = static_cast<uint8_t*>(dst);
    if (sd == dd && sd == Depth::U8) return convert_int<uint8_t, 255>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb);
    if (sd == dd && sd == Depth::U16) return convert_int<uint16_t, 32768>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb);
    const size_t sbpp = bytes_per_pixel(sd), dbpp = bytes_per_pixel(dd);
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = s8 + y * src_rb;
        uint8_t* d = d8 + y * dst_rb;
        for (int x = 0; x < w; ++x, s += sbpp, d += dbpp) {
            float a = load(s, sd, 0), r = load(s, sd, 1), g = load(s, sd, 2), b = load(s, sd, 3);
            const float ac = std::clamp(a, 0.0f, 1.0f);
            if (keep_alpha) {
                if (mode == AlphaMode::Premultiplied) {
                    if (ac <= 0.0f) {
                        r = g = b = 0.0f;
                    } else if (ac < 1.0f) {
                        r /= ac;
                        g /= ac;
                        b /= ac;
                    }
                }
                a = ac;
            } else {
                if (mode == AlphaMode::Straight) {
                    r *= ac;
                    g *= ac;
                    b *= ac;
                }
                a = 1.0f;
            }
            store(d, dd, 0, b);
            store(d, dd, 1, g);
            store(d, dd, 2, r);
            store(d, dd, 3, a);
        }
    }
}
}  // namespace rfx::ae::ref
