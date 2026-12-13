// One row of Premiere's packed float VUYA (V, U, Y, A; Y 0..1, U/V -0.5..0.5) to 16-bit
// limited-range Y, U, V planes and a full-range A plane: how the core takes VUYA32F frames.
// In a header so the host plug-in can do the same conversion straight into the encoder
// process's shared memory (include/reflekt/encoder_ipc.h): the frames the encoder process
// gets are then bit for bit the ones the core would have made itself.
#pragma once

#include <smmintrin.h>  // SSE4.1

#include <algorithm>
#include <cstdint>

namespace rkpix {

// One row of packed float V,U,Y,A -> 16-bit limited-range Y, U, V and full-range A.
// SSE4.1, 4 pixels per step: the scalar loop took ~14 ms per 1080p frame on the
// host's push thread.
inline void vuya32f_row(const float* s, uint16_t* y, uint16_t* u, uint16_t* v, uint16_t* a, int w) {
    auto q = [](float x) { return (uint16_t)std::clamp(x + 0.5f, 0.0f, 65535.0f); };
    const __m128 c_scale = _mm_set1_ps(224.0f * 256.0f), c_off = _mm_set1_ps(128.0f * 256.0f + 0.5f);
    const __m128 y_scale = _mm_set1_ps(219.0f * 256.0f), y_off = _mm_set1_ps(16.0f * 256.0f + 0.5f);
    const __m128 a_scale = _mm_set1_ps(65535.0f), half = _mm_set1_ps(0.5f);
    const __m128 lo = _mm_setzero_ps(), hi = _mm_set1_ps(65535.0f);
    // Same rounding as q(): add 0.5, clamp, truncate.
    auto to_u16 = [&](__m128 x) { return _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(x, lo), hi)); };
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        __m128i out[4][2];
        for (int k = 0; k < 2; ++k) {
            __m128 p0 = _mm_loadu_ps(s + 4 * (x + 4 * k)), p1 = _mm_loadu_ps(s + 4 * (x + 4 * k) + 4);
            __m128 p2 = _mm_loadu_ps(s + 4 * (x + 4 * k) + 8), p3 = _mm_loadu_ps(s + 4 * (x + 4 * k) + 12);
            _MM_TRANSPOSE4_PS(p0, p1, p2, p3);  // p0 = V, p1 = U, p2 = Y, p3 = A of 4 pixels
            out[0][k] = to_u16(_mm_add_ps(_mm_mul_ps(p2, y_scale), y_off));
            out[1][k] = to_u16(_mm_add_ps(_mm_mul_ps(p1, c_scale), c_off));
            out[2][k] = to_u16(_mm_add_ps(_mm_mul_ps(p0, c_scale), c_off));
            out[3][k] = to_u16(_mm_add_ps(_mm_mul_ps(p3, a_scale), half));
        }
        _mm_storeu_si128((__m128i*)(y + x), _mm_packus_epi32(out[0][0], out[0][1]));
        _mm_storeu_si128((__m128i*)(u + x), _mm_packus_epi32(out[1][0], out[1][1]));
        _mm_storeu_si128((__m128i*)(v + x), _mm_packus_epi32(out[2][0], out[2][1]));
        _mm_storeu_si128((__m128i*)(a + x), _mm_packus_epi32(out[3][0], out[3][1]));
    }
    for (; x < w; ++x) {
        v[x] = q((128.0f + 224.0f * s[4 * x + 0]) * 256.0f);
        u[x] = q((128.0f + 224.0f * s[4 * x + 1]) * 256.0f);
        y[x] = q((16.0f + 219.0f * s[4 * x + 2]) * 256.0f);
        a[x] = q(s[4 * x + 3] * 65535.0f);
    }
}

}  // namespace rkpix
