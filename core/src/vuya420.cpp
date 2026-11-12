#include "vuya420.h"

#include <smmintrin.h>  // SSE4.1

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <cstdint>
#include <thread>
#include <utility>
#include <vector>

namespace rk {
namespace {

// Taps for source offsets -3..+4 around each output pair, over 640 (exact for Keys a = -0.6
// sampled at +-0.25, 0.75, 1.25, 1.75): -9 -27 77 279 279 77 -27 -9.
constexpr int T0 = -9, T1 = -27, T2 = 77, T3 = 279;
constexpr float kNorm = 1.0f / (640.0f * 640.0f);

// One source row split into luma and even/odd chroma columns. e/d are indexed by pair
// + 2, with two replicated pairs of padding on each side (source columns -4..W+3).
struct Split {
    std::vector<uint8_t> eu, du, ev, dv;
    explicit Split(int pairs) : eu(pairs + 4), du(pairs + 4), ev(pairs + 4), dv(pairs + 4) {}
};

void split_row(const uint8_t* s, int w, uint8_t* y, Split& o) {
    const int pairs = w / 2;
    uint8_t *eu = o.eu.data() + 2, *du = o.du.data() + 2, *ev = o.ev.data() + 2, *dv = o.dv.data() + 2;
    int x = 0;
    const __m128i lo8 = _mm_set1_epi32(0xFF), lo8w = _mm_set1_epi16(0xFF);
    // 16 pixels (64 bytes) per step: bytes are V U Y A.
    for (; x + 16 <= w; x += 16) {
        __m128i p0 = _mm_loadu_si128((const __m128i*)(s + 4 * x)), p1 = _mm_loadu_si128((const __m128i*)(s + 4 * x + 16));
        __m128i p2 = _mm_loadu_si128((const __m128i*)(s + 4 * x + 32)), p3 = _mm_loadu_si128((const __m128i*)(s + 4 * x + 48));
        auto plane = [&](int shift) {
            __m128i a = _mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(p0, shift), lo8), _mm_and_si128(_mm_srli_epi32(p1, shift), lo8));
            __m128i b = _mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(p2, shift), lo8), _mm_and_si128(_mm_srli_epi32(p3, shift), lo8));
            return _mm_packus_epi16(a, b);  // 16 bytes, pixel order
        };
        if (y) _mm_storeu_si128((__m128i*)(y + x), plane(16));
        __m128i u = plane(8), v = plane(0);
        const int m = x / 2;
        _mm_storel_epi64((__m128i*)(eu + m), _mm_packus_epi16(_mm_and_si128(u, lo8w), _mm_setzero_si128()));
        _mm_storel_epi64((__m128i*)(du + m), _mm_packus_epi16(_mm_srli_epi16(u, 8), _mm_setzero_si128()));
        _mm_storel_epi64((__m128i*)(ev + m), _mm_packus_epi16(_mm_and_si128(v, lo8w), _mm_setzero_si128()));
        _mm_storel_epi64((__m128i*)(dv + m), _mm_packus_epi16(_mm_srli_epi16(v, 8), _mm_setzero_si128()));
    }
    for (; x < w; x += 2) {
        const uint8_t* p = s + 4 * x;
        if (y) y[x] = p[2], y[x + 1] = p[6];
        eu[x / 2] = p[1], du[x / 2] = p[5], ev[x / 2] = p[0], dv[x / 2] = p[4];
    }
    // Replicate the edge pixels: source columns -4..-1 are column 0 (e[2]), W..W+3 are W-1 (d[pairs+1]).
    for (auto [e, d] : {std::pair{&o.eu, &o.du}, std::pair{&o.ev, &o.dv}}) {
        const uint8_t first = (*e)[2], last = (*d)[pairs + 1];
        (*e)[0] = (*e)[1] = (*d)[0] = (*d)[1] = first;
        (*e)[pairs + 2] = (*e)[pairs + 3] = (*d)[pairs + 2] = (*d)[pairs + 3] = last;
    }
}

// Horizontal pass: out[o] = sum of taps over source columns 2o-3..2o+4, saturated like
// swscale's 15-bit intermediate (int16 holding value * 128: -256 .. 255.99), which clips
// the ringing of hard edges before the vertical pass.
constexpr int kHMin = -256 * 640, kHMax = 32767 * 640 / 128;
void hfilter(const uint8_t* e, const uint8_t* d, int pairs, int32_t* out) {
    const __m128i z = _mm_setzero_si128();
    const __m128i t01 = _mm_set_epi16(T1, T0, T1, T0, T1, T0, T1, T0), t23 = _mm_set_epi16(T3, T2, T3, T2, T3, T2, T3, T2);
    const __m128i lo = _mm_set1_epi32(kHMin), hi = _mm_set1_epi32(kHMax);
    auto ld = [&](const uint8_t* p) { return _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)p), z); };  // 8 x u8 -> i16
    int o = 0;
    for (; o + 8 <= pairs; o += 8) {
        const __m128i s0 = _mm_add_epi16(ld(d + o), ld(e + o + 4));      // x T0
        const __m128i s1 = _mm_add_epi16(ld(e + o + 1), ld(d + o + 3));  // x T1
        const __m128i s2 = _mm_add_epi16(ld(d + o + 1), ld(e + o + 3));  // x T2
        const __m128i s3 = _mm_add_epi16(ld(e + o + 2), ld(d + o + 2));  // x T3
        __m128i a = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(s0, s1), t01), _mm_madd_epi16(_mm_unpacklo_epi16(s2, s3), t23));
        __m128i b = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(s0, s1), t01), _mm_madd_epi16(_mm_unpackhi_epi16(s2, s3), t23));
        _mm_storeu_si128((__m128i*)(out + o), _mm_min_epi32(_mm_max_epi32(a, lo), hi));
        _mm_storeu_si128((__m128i*)(out + o + 4), _mm_min_epi32(_mm_max_epi32(b, lo), hi));
    }
    for (; o < pairs; ++o) {
        const int32_t v = T0 * (d[o] + e[o + 4]) + T1 * (e[o + 1] + d[o + 3]) + T2 * (d[o + 1] + e[o + 3]) + T3 * (e[o + 2] + d[o + 2]);
        out[o] = std::clamp(v, kHMin, kHMax);
    }
}

// Vertical pass over 8 filtered rows -> one output row of 8-bit chroma.
void vfilter(const int32_t* const r[8], int pairs, uint8_t* out) {
    const __m128i t0 = _mm_set1_epi32(T0), t1 = _mm_set1_epi32(T1), t2 = _mm_set1_epi32(T2), t3 = _mm_set1_epi32(T3);
    const __m128 norm = _mm_set1_ps(kNorm), half = _mm_set1_ps(0.5f), zero = _mm_setzero_ps(), top = _mm_set1_ps(255.0f);
    auto at = [&](int k, int o) { return _mm_loadu_si128((const __m128i*)(r[k] + o)); };
    auto four = [&](int o) {
        __m128i acc = _mm_mullo_epi32(_mm_add_epi32(at(0, o), at(7, o)), t0);
        acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_add_epi32(at(1, o), at(6, o)), t1));
        acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_add_epi32(at(2, o), at(5, o)), t2));
        acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_add_epi32(at(3, o), at(4, o)), t3));
        __m128 v = _mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(acc), norm), half);
        return _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(v, zero), top));
    };
    int o = 0;
    for (; o + 8 <= pairs; o += 8) {
        __m128i w = _mm_packs_epi32(four(o), four(o + 4));
        _mm_storel_epi64((__m128i*)(out + o), _mm_packus_epi16(w, w));
    }
    for (; o < pairs; ++o) {
        // |acc| <= (2 * 392)^2 * 255 < 2^28: fits int32.
        const int32_t acc = T0 * (r[0][o] + r[7][o]) + T1 * (r[1][o] + r[6][o]) + T2 * (r[2][o] + r[5][o]) + T3 * (r[3][o] + r[4][o]);
        out[o] = (uint8_t)std::clamp((float)acc * kNorm + 0.5f, 0.0f, 255.0f);
    }
}

// What one band needs besides the frames; kept between frames by Vuya420Converter.
struct Scratch {
    int pairs = -1;
    Split sp{0};
    std::vector<int32_t> ring_u, ring_v;  // the last 8 horizontally filtered rows per chroma plane, keyed by source row
    void fit(int p) {
        if (p == pairs) return;
        pairs = p;
        sp = Split(p);
        ring_u.assign(8 * (size_t)p, 0);
        ring_v.assign(8 * (size_t)p, 0);
    }
};

void convert_band(const AVFrame* src, AVFrame* dst, int p0, int p1, Scratch& sc) {
    const int w = src->width, h = src->height, pairs = w / 2;
    sc.fit(pairs);
    Split& sp = sc.sp;
    auto row_u = [&](int y) { return sc.ring_u.data() + (size_t)(y & 7) * pairs; };
    auto row_v = [&](int y) { return sc.ring_v.data() + (size_t)(y & 7) * pairs; };
    auto load = [&](int y) {  // y may be outside the frame: replicate the edge row
        const int yc = std::clamp(y, 0, h - 1);
        const bool own_luma = y == yc && y >= 2 * p0 && y < 2 * p1;
        split_row(src->data[0] + (ptrdiff_t)yc * src->linesize[0], w, own_luma ? dst->data[0] + (ptrdiff_t)y * dst->linesize[0] : nullptr, sp);
        hfilter(sp.eu.data(), sp.du.data(), pairs, row_u(y + 8));  // +8 keeps the index non-negative for y >= -8
        hfilter(sp.ev.data(), sp.dv.data(), pairs, row_v(y + 8));
    };
    for (int y = 2 * p0 - 3; y < 2 * p0 + 3; ++y) load(y);
    for (int p = p0; p < p1; ++p) {
        load(2 * p + 3);
        load(2 * p + 4);
        const int b = 2 * p - 3 + 8;
        for (int c = 0; c < 2; ++c) {
            const int32_t* rows[8];
            for (int k = 0; k < 8; ++k) rows[k] = c == 0 ? row_u(b + k) : row_v(b + k);
            vfilter(rows, pairs, dst->data[1 + c] + (ptrdiff_t)p * dst->linesize[1 + c]);
        }
    }
}

// Bands for a frame: never thinner than 16 chroma rows.
int band_count(const AVFrame* src, int threads) { return std::clamp(threads, 1, std::max(1, src->height / 2 / 16)); }

}  // namespace

void vuya_to_yuv420p(const AVFrame* src, AVFrame* dst, int threads) {
    const int rows = src->height / 2;
    const int n = band_count(src, threads);
    std::vector<Scratch> scratch(n);
    if (n == 1) {
        convert_band(src, dst, 0, rows, scratch[0]);
        return;
    }
    std::vector<std::thread> pool;
    for (int i = 1; i < n; ++i) pool.emplace_back([&, i] { convert_band(src, dst, rows * i / n, rows * (i + 1) / n, scratch[i]); });
    convert_band(src, dst, 0, rows / n, scratch[0]);
    for (auto& t : pool) t.join();
}

// ---- Vuya420Converter: the same bands on threads that stay between frames ----

struct Vuya420Converter::Impl {
    int threads = 1;
    std::vector<std::thread> workers;  // band i + 1 belongs to workers[i]
    std::vector<Scratch> scratch;
    std::mutex m;
    std::condition_variable work, done;
    const AVFrame* src = nullptr;
    AVFrame* dst = nullptr;
    int bands = 0;
    uint64_t job = 0;
    int pending = 0;
    bool quit = false;

    void run(int band) {
        uint64_t seen = 0;
        for (;;) {
            std::unique_lock lk(m);
            work.wait(lk, [&] { return quit || job != seen; });
            if (quit) return;
            seen = job;
            const AVFrame* s = src;
            AVFrame* d = dst;
            const int n = bands;
            lk.unlock();
            if (band < n) {
                const int rows = s->height / 2;
                convert_band(s, d, rows * band / n, rows * (band + 1) / n, scratch[band]);
            }
            lk.lock();
            if (--pending == 0) done.notify_one();
        }
    }
};

Vuya420Converter::Vuya420Converter(int threads) : d_(std::make_unique<Impl>()) {
    d_->threads = std::max(1, threads);
    d_->scratch.resize(d_->threads);
}

Vuya420Converter::~Vuya420Converter() {
    {
        std::lock_guard lk(d_->m);
        d_->quit = true;
    }
    d_->work.notify_all();
    for (auto& t : d_->workers) t.join();
}

void Vuya420Converter::convert(const AVFrame* src, AVFrame* dst) {
    Impl& d = *d_;
    const int rows = src->height / 2;
    const int n = band_count(src, d.threads);
    if (n == 1) {
        convert_band(src, dst, 0, rows, d.scratch[0]);
        return;
    }
    if (d.workers.empty())  // started with the first frame that needs them
        for (int i = 1; i < d.threads; ++i) d.workers.emplace_back([&d, i] { d.run(i); });
    {
        std::lock_guard lk(d.m);
        d.src = src;
        d.dst = dst;
        d.bands = n;
        d.pending = (int)d.workers.size();
        ++d.job;
    }
    d.work.notify_all();
    convert_band(src, dst, 0, rows / n, d.scratch[0]);
    std::unique_lock lk(d.m);
    d.done.wait(lk, [&] { return d.pending == 0; });
}

}  // namespace rk
