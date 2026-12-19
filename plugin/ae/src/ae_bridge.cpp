#include "ae_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

#include <smmintrin.h>  // SSE4.1, as the core's frame converters use

namespace rfx::ae {

// ---------------------------------------------------------------- output options

namespace {
// Layout (all integers little-endian):
//   "RFLKaeio" | u32 version (1) | u32 id length | id bytes | u32 json length | json bytes
constexpr char kMagic[8] = {'R', 'F', 'L', 'K', 'a', 'e', 'i', 'o'};
constexpr uint32_t kOptionsVersion = 1;
// A scene is a few KB; anything this large is not ours (or is damaged).
constexpr uint32_t kMaxField = 64u * 1024u * 1024u;

void put_u32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
bool get_u32(const uint8_t*& p, const uint8_t* end, uint32_t& v) {
    if (end - p < 4) return false;
    v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    p += 4;
    return true;
}
bool get_str(const uint8_t*& p, const uint8_t* end, std::string& s) {
    uint32_t n = 0;
    if (!get_u32(p, end, n) || n > kMaxField || (size_t)(end - p) < n) return false;
    s.assign(reinterpret_cast<const char*>(p), n);
    p += n;
    return true;
}
}  // namespace

std::vector<uint8_t> flatten(const Options& o) {
    std::vector<uint8_t> b(kMagic, kMagic + sizeof kMagic);
    put_u32(b, kOptionsVersion);
    put_u32(b, (uint32_t)o.scene_id.size());
    b.insert(b.end(), o.scene_id.begin(), o.scene_id.end());
    put_u32(b, (uint32_t)o.scene_json.size());
    b.insert(b.end(), o.scene_json.begin(), o.scene_json.end());
    return b;
}

bool inflate(const void* data, size_t size, Options& out) {
    if (!data || size < sizeof kMagic + 4) return false;
    auto* p = static_cast<const uint8_t*>(data);
    const uint8_t* end = p + size;
    if (std::memcmp(p, kMagic, sizeof kMagic) != 0) return false;
    p += sizeof kMagic;
    uint32_t version = 0;
    if (!get_u32(p, end, version) || version != kOptionsVersion) return false;
    Options o;
    if (!get_str(p, end, o.scene_id) || !get_str(p, end, o.scene_json)) return false;
    // AE may hand back a handle larger than what was written (it rounds allocations up);
    // the rest must be padding.
    for (; p < end; ++p)
        if (*p != 0) return false;
    out = std::move(o);
    return true;
}

// ---------------------------------------------------------------- time

Rational fps_from_fixed(int32_t fixed) {
    if (fixed <= 0) return {0, 1};
    const double f = fixed / 65536.0;
    // 16.16 keeps about 1.5e-5 fps of precision; the broadcast rates are further apart than that.
    for (int base : {24, 30, 48, 60, 120, 240}) {
        const double ntsc = base * 1000.0 / 1001.0;
        if (std::fabs(f - ntsc) < 0.001) return {base * 1000, 1001};
    }
    const double whole = std::round(f);
    if (std::fabs(f - whole) < 0.0005) return {(int32_t)whole, 1};
    int32_t num = (int32_t)std::llround(f * 1000.0), den = 1000;
    int32_t g = std::gcd(num, den);
    return {num / g, den / g};
}

int64_t frames_in(int64_t value, uint32_t scale, Rational fps) {
    if (scale == 0 || fps.den <= 0 || fps.num <= 0 || value < 0) return -1;
    const long double v = (long double)value * fps.num / ((long double)scale * fps.den);
    return (int64_t)std::llround((double)v);
}

int64_t sample_at(int64_t value, uint32_t scale, double sample_rate) {
    if (scale == 0) return 0;
    return (int64_t)std::llround((double)((long double)value * sample_rate / scale));
}

// ---------------------------------------------------------------- output path

std::string with_extension(const std::string& path, const std::string& ext) {
    if (ext.empty()) return path;
    const size_t sep = path.find_last_of("\\/");
    const size_t name = sep == std::string::npos ? 0 : sep + 1;
    const size_t dot = path.find_last_of('.');
    std::string stem = (dot != std::string::npos && dot > name) ? path.substr(0, dot) : path;
    return stem + "." + ext;
}

// ---------------------------------------------------------------- pixels

size_t bytes_per_pixel(Depth d) { return d == Depth::U8 ? 4 : d == Depth::U16 ? 8 : 16; }

Depth depth_from_bits(int bits) {
    if (bits >= 96) return Depth::F32;
    if (bits >= 48) return Depth::U16;
    return Depth::U8;
}

int output_depth_bits(bool deep, bool alpha) {
    if (deep) return alpha ? 64 : 48;
    return alpha ? 32 : 24;
}

namespace {
constexpr float kU8 = 255.0f;
constexpr float kU16 = 32768.0f;

// AE hands over {a, r, g, b}; the encoder wants {b, g, r, a}. One byte shuffle per 16 bytes does it.
const __m128i kShuffle8 = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
const __m128i kShuffle16 = _mm_setr_epi8(6, 7, 4, 5, 2, 3, 0, 1, 14, 15, 12, 13, 10, 11, 8, 9);

// 8 bits: the two divisions, looked up. unpremul[a][c] = min(255, (c*255 + a/2) / a), and
// mul[a][c] = (c*a + 127) / 255, exactly as the plain formulas give them.
struct Tables8 {
    uint8_t unpremul[256][256];
    uint8_t mul[256][256];
    Tables8() {
        for (uint32_t a = 0; a < 256; ++a)
            for (uint32_t c = 0; c < 256; ++c) {
                unpremul[a][c] = a == 0 ? 0 : a == 255 ? (uint8_t)c : (uint8_t)std::min<uint32_t>(255, (c * 255 + a / 2) / a);
                mul[a][c] = (uint8_t)((c * a + 127) / 255);
            }
    }
};
const Tables8& tables8() {
    static const Tables8 t;
    return t;
}

// The whole row in BGRA order: the alpha set to opaque, or kept (clamped to Max for 16 bits).
void shuffle_row8(const uint8_t* s, uint8_t* d, int w, bool opaque) {
    const __m128i alpha = _mm_set1_epi32(opaque ? (int)0xFF000000u : 0);
    int x = 0;
    for (; x + 4 <= w; x += 4, s += 16, d += 16) {
        __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s)), kShuffle8);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d), _mm_or_si128(v, alpha));
    }
    for (; x < w; ++x, s += 4, d += 4) {
        d[0] = s[3];
        d[1] = s[2];
        d[2] = s[1];
        d[3] = opaque ? 255 : s[0];
    }
}
void shuffle_row16(const uint16_t* s, uint16_t* d, int w, bool opaque) {
    const __m128i max = _mm_set1_epi16(INT16_MIN);
    // Lanes 3 and 7 hold the alpha.
    const __m128i amask = _mm_setr_epi16(0, 0, 0, -1, 0, 0, 0, -1);
    int x = 0;
    for (; x + 2 <= w; x += 2, s += 8, d += 8) {
        __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s)), kShuffle16);
        __m128i a = opaque ? max : _mm_min_epu16(v, max);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d), _mm_blendv_epi8(v, a, amask));
    }
    for (; x < w; ++x, s += 4, d += 4) {
        d[0] = s[3];
        d[1] = s[2];
        d[2] = s[1];
        d[3] = opaque ? 32768 : std::min<uint16_t>(s[0], 32768);
    }
}

// Integer path when the depth stays the same: 8 or 16 bits (max = 255 or 32768).
// Straight alpha kept and premultiplied composited on black only reorder the channels.
template <class T, uint32_t Max>
void convert_int(const uint8_t* src, ptrdiff_t src_rb, int w, int h, AlphaMode mode, bool keep_alpha, uint8_t* dst,
                 ptrdiff_t dst_rb) {
    const bool reorder_only = keep_alpha == (mode == AlphaMode::Straight);
    const Tables8* t8 = (Max == 255 && !reorder_only) ? &tables8() : nullptr;
    for (int y = 0; y < h; ++y) {
        auto* s = reinterpret_cast<const T*>(src + y * src_rb);
        auto* d = reinterpret_cast<T*>(dst + y * dst_rb);
        if (reorder_only) {
            if constexpr (Max == 255)
                shuffle_row8(s, d, w, !keep_alpha);
            else
                shuffle_row16(s, d, w, !keep_alpha);
            continue;
        }
        for (int x = 0; x < w; ++x, s += 4, d += 4) {
            if constexpr (Max == 255) {
                // Four opaque pixels come out the same either way: reordered only.
                if (s[0] == 255 && x + 4 <= w && s[4] == 255 && s[8] == 255 && s[12] == 255) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(d),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s)), kShuffle8));
                    x += 3, s += 12, d += 12;
                    continue;
                }
            }
            const uint32_t a = std::min<uint32_t>(s[0], Max);
            uint32_t r = s[1], g = s[2], b = s[3];
            if (keep_alpha) {  // premultiplied: back to straight for the encoder
                if constexpr (Max == 255) {
                    r = t8->unpremul[a][r];
                    g = t8->unpremul[a][g];
                    b = t8->unpremul[a][b];
                } else if (a == 0) {
                    r = g = b = 0;
                } else if (a < Max) {
                    // (c*Max + a/2) / a, by one reciprocal instead of three divisions. Adding half before
                    // the multiply keeps the rounding off every integer, so this gives the same result for
                    // every 16-bit value and alpha (checked for all of them).
                    const double inv = 1.0 / a;
                    auto unpremul = [&](uint32_t c) {
                        return std::min<uint32_t>(Max, (uint32_t)(((double)(c * Max + a / 2) + 0.5) * inv));
                    };
                    r = unpremul(r), g = unpremul(g), b = unpremul(b);
                }
                d[3] = (T)a;
            } else {  // straight, composited on black
                if constexpr (Max == 255) {
                    r = t8->mul[a][r];
                    g = t8->mul[a][g];
                    b = t8->mul[a][b];
                } else if (a < Max) {
                    r = (r * a + Max / 2) / Max;
                    g = (g * a + Max / 2) / Max;
                    b = (b * a + Max / 2) / Max;
                }
                d[3] = (T)Max;
            }
            d[0] = (T)b;
            d[1] = (T)g;
            d[2] = (T)r;
        }
    }
}

template <Depth D>
float load(const uint8_t* p, int i) {
    if constexpr (D == Depth::U8) return p[i] / kU8;
    else if constexpr (D == Depth::U16) return reinterpret_cast<const uint16_t*>(p)[i] / kU16;
    else return reinterpret_cast<const float*>(p)[i];
}
template <Depth D>
void store(uint8_t* p, int i, float v) {
    if constexpr (D == Depth::U8) p[i] = (uint8_t)(std::clamp(v, 0.0f, 1.0f) * kU8 + 0.5f);
    else if constexpr (D == Depth::U16) reinterpret_cast<uint16_t*>(p)[i] = (uint16_t)(std::clamp(v, 0.0f, 1.0f) * kU16 + 0.5f);
    else reinterpret_cast<float*>(p)[i] = v;
}

// Through float: 32-bit projects, and any change of depth. One copy of the loop per pair of depths,
// so the depth checks stay out of the per-pixel work.
template <Depth SD, Depth DD>
void convert_float(const uint8_t* s8, ptrdiff_t src_rb, int w, int h, AlphaMode mode, bool keep_alpha, uint8_t* d8,
                   ptrdiff_t dst_rb) {
    constexpr size_t sbpp = SD == Depth::U8 ? 4 : SD == Depth::U16 ? 8 : 16;
    constexpr size_t dbpp = DD == Depth::U8 ? 4 : DD == Depth::U16 ? 8 : 16;
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = s8 + y * src_rb;
        uint8_t* d = d8 + y * dst_rb;
        for (int x = 0; x < w; ++x, s += sbpp, d += dbpp) {
            float a = load<SD>(s, 0), r = load<SD>(s, 1), g = load<SD>(s, 2), b = load<SD>(s, 3);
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
            store<DD>(d, 0, b);
            store<DD>(d, 1, g);
            store<DD>(d, 2, r);
            store<DD>(d, 3, a);
        }
    }
}

template <Depth SD>
void convert_from(const uint8_t* s, ptrdiff_t src_rb, int w, int h, AlphaMode mode, bool keep_alpha, uint8_t* d,
                  ptrdiff_t dst_rb, Depth dd) {
    switch (dd) {
        case Depth::U8: return convert_float<SD, Depth::U8>(s, src_rb, w, h, mode, keep_alpha, d, dst_rb);
        case Depth::U16: return convert_float<SD, Depth::U16>(s, src_rb, w, h, mode, keep_alpha, d, dst_rb);
        default: return convert_float<SD, Depth::F32>(s, src_rb, w, h, mode, keep_alpha, d, dst_rb);
    }
}
}  // namespace

void argb_to_bgra(const void* src, ptrdiff_t src_rb, int w, int h, Depth sd, AlphaMode mode, bool keep_alpha, void* dst,
                  ptrdiff_t dst_rb, Depth dd) {
    auto* s8 = static_cast<const uint8_t*>(src);
    auto* d8 = static_cast<uint8_t*>(dst);
    if (sd == dd && sd == Depth::U8) return convert_int<uint8_t, 255>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb);
    if (sd == dd && sd == Depth::U16) return convert_int<uint16_t, 32768>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb);
    switch (sd) {
        case Depth::U8: return convert_from<Depth::U8>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb, dd);
        case Depth::U16: return convert_from<Depth::U16>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb, dd);
        default: return convert_from<Depth::F32>(s8, src_rb, w, h, mode, keep_alpha, d8, dst_rb, dd);
    }
}

// ---------------------------------------------------------------- audio

size_t bytes_per_sample(SampleFormat f) {
    switch (f) {
        case SampleFormat::U8: return 1;
        case SampleFormat::S16: return 2;
        default: return 4;
    }
}

void audio_to_float(const void* src, SampleFormat f, size_t n, float* dst) {
    switch (f) {
        case SampleFormat::U8: {
            auto* s = static_cast<const uint8_t*>(src);
            for (size_t i = 0; i < n; ++i) dst[i] = ((int)s[i] - 128) / 128.0f;
            break;
        }
        case SampleFormat::S16: {
            auto* s = static_cast<const int16_t*>(src);
            for (size_t i = 0; i < n; ++i) dst[i] = s[i] / 32768.0f;
            break;
        }
        case SampleFormat::S32: {
            auto* s = static_cast<const int32_t*>(src);
            for (size_t i = 0; i < n; ++i) dst[i] = (float)(s[i] / 2147483648.0);
            break;
        }
        case SampleFormat::F32:
            std::memcpy(dst, src, n * sizeof(float));
            break;
    }
}

// ---------------------------------------------------------------- the export

Export::~Export() {
    if (ex_ && f_.destroy) {
        if (!finished_ && f_.cancel) f_.cancel(ex_);
        f_.destroy(ex_);  // removes partial files of an export that did not finish
    }
}

rk_result Export::fail(rk_result r) {
    if (r != RK_OK && error_.empty() && ex_ && f_.last_error) {
        const char* e = f_.last_error(ex_);
        error_ = e && *e ? e : "the Reflekt core stopped the export (" + std::to_string((int)r) + ")";
    }
    return r;
}

std::string Export::error() const {
    std::lock_guard lk(mu_);
    return error_;
}

rk_result Export::begin(const CoreFns& fns, rk_context* ctx, rk_scene* scene, const ExportSpec& spec) {
    std::lock_guard lk(mu_);
    if (ex_ || !fns.begin || !scene) return RK_E_INVALID_ARG;
    if (spec.video && (spec.width <= 0 || spec.height <= 0 || spec.fps.num <= 0 || spec.fps.den <= 0)) {
        error_ = "invalid video dimensions or frame rate";
        return RK_E_INVALID_ARG;
    }
    f_ = fns;
    spec_ = spec;
    if (spec_.channels < 1 || spec_.channels > 2) spec_.channels = 2;

    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = spec_.width;
    vi.height = spec_.height;
    vi.par_num = spec_.par_num > 0 ? spec_.par_num : 1;
    vi.par_den = spec_.par_den > 0 ? spec_.par_den : 1;
    vi.fps_num = spec_.fps.num;
    vi.fps_den = spec_.fps.den;
    vi.timebase_num = spec_.fps.den;
    vi.timebase_den = spec_.fps.num;
    vi.field_order = RK_FIELD_PROGRESSIVE;
    vi.pixel_format = spec_.depth == Depth::F32 ? RK_PIX_BGRA32F : spec_.depth == Depth::U16 ? RK_PIX_BGRA16 : RK_PIX_BGRA8;
    // RGB in Rec.709, or Rec.2020 with the scene's HDR curve (AE's output colour profile has
    // to match: see docs/after-effects.md).
    const bool hdr = spec_.hdr == "pq" || spec_.hdr == "hlg";
    vi.color_space = hdr ? 9 : 1;
    vi.color_primaries = hdr ? 9 : 1;
    vi.color_transfer = spec_.hdr == "pq" ? 16 : spec_.hdr == "hlg" ? 18 : 1;
    vi.has_alpha = spec_.alpha ? 1 : 0;
    vi.total_frames = spec_.total_frames;

    rk_audio_info ai{};
    ai.struct_size = sizeof ai;
    ai.sample_rate = spec_.sample_rate;
    ai.channels = spec_.channels;
    ai.channel_layout = spec_.channels == 1 ? "mono" : "stereo";
    ai.planar_float = 0;  // interleaved, as AE delivers it
    ai.track_index = -1;

    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = scene;
    d.host_output_path = spec_.path.c_str();
    d.video = spec_.video ? &vi : nullptr;
    d.audio = spec_.audio ? &ai : nullptr;
    d.audio_count = spec_.audio ? 1u : 0u;

    rk_export* ex = nullptr;
    rk_result r = f_.begin(ctx, &d, &ex);
    if (r != RK_OK) {
        const char* e = ex && f_.last_error ? f_.last_error(ex) : (f_.context_last_error ? f_.context_last_error(ctx) : nullptr);
        error_ = e && *e ? e : "the Reflekt core could not start the export (" + std::to_string((int)r) + ")";
        if (ex && f_.destroy) f_.destroy(ex);
        return r;
    }
    ex_ = ex;
    if (spec_.video) frame_.assign((size_t)spec_.width * spec_.height * bytes_per_pixel(spec_.depth), 0);
    return RK_OK;
}

rk_result Export::push_last(int64_t times) {
    rk_video_frame vf{};
    vf.struct_size = sizeof vf;
    vf.planes[0] = frame_.data();
    vf.strides[0] = (int32_t)((size_t)spec_.width * bytes_per_pixel(spec_.depth));
    for (int64_t i = 0; i < times; ++i) {
        vf.pts = frames_sent_;
        rk_result r = f_.push_video(ex_, &vf);
        if (r != RK_OK) return fail(r);
        ++frames_sent_;
    }
    return RK_OK;
}

rk_result Export::push_floats(const float* interleaved, int64_t frames) {
    // The core copies; one pointer to interleaved samples (planar_float = 0).
    const int64_t chunk = 4096;
    for (int64_t done = 0; done < frames;) {
        const int32_t n = (int32_t)std::min(chunk, frames - done);
        const float* p = interleaved + done * spec_.channels;
        rk_result r = f_.push_audio(ex_, 0, &p, n);
        if (r != RK_OK) return fail(r);
        done += n;
        samples_sent_ += n;
    }
    return RK_OK;
}

rk_result Export::push_silence(int64_t frames) {
    std::vector<float> zero((size_t)std::min<int64_t>(frames, 4096) * spec_.channels, 0.0f);
    while (frames > 0) {
        const int64_t n = std::min<int64_t>(frames, 4096);
        if (rk_result r = push_floats(zero.data(), n); r != RK_OK) return r;
        frames -= n;
    }
    return RK_OK;
}

rk_result Export::add_frame(int64_t index, int64_t repeat, const void* argb, ptrdiff_t rowbytes, int width, int height,
                            Depth depth, AlphaMode alpha) {
    std::lock_guard lk(mu_);
    if (!ex_ || finished_) return RK_E_INVALID_ARG;
    if (!spec_.video) return RK_OK;  // the scene writes no video: AE still renders frames
    if (!argb || width != spec_.width || height != spec_.height) {
        error_ = "After Effects sent a " + std::to_string(width) + "x" + std::to_string(height) + " frame for a " +
                 std::to_string(spec_.width) + "x" + std::to_string(spec_.height) + " export";
        return RK_E_INVALID_ARG;
    }
    if (repeat < 1) repeat = 1;
    // Frames already written (AE sending one again) are not written twice.
    if (index < next_index_) {
        repeat -= next_index_ - index;
        index = next_index_;
        if (repeat <= 0) return RK_OK;
    }
    // A gap: keep AE's timing by holding the previous frame.
    if (index > next_index_ && have_frame_) {
        if (rk_result r = push_last(index - next_index_); r != RK_OK) return r;
        next_index_ = index;
    }
    argb_to_bgra(argb, rowbytes, width, height, depth, alpha, spec_.alpha, frame_.data(),
                 (ptrdiff_t)((size_t)width * bytes_per_pixel(spec_.depth)), spec_.depth);
    have_frame_ = true;
    const int64_t times = repeat + (index - next_index_);  // a gap at the very start shows this frame
    if (rk_result r = push_last(times); r != RK_OK) return r;
    next_index_ = index + repeat;
    return spec_.audio && queued_.size() > head_ ? drain_audio(false) : RK_OK;
}

rk_result Export::add_audio(int64_t start_sample, const void* data, SampleFormat f, size_t frames) {
    std::lock_guard lk(mu_);
    if (!ex_ || finished_) return RK_E_INVALID_ARG;
    if (!spec_.audio || !spec_.audio_from_host || !data || frames == 0) return RK_OK;
    if (!have_audio_origin_) {
        audio_origin_ = start_sample;
        have_audio_origin_ = true;
    }
    const size_t ch = (size_t)spec_.channels;
    const int64_t start = start_sample - audio_origin_;
    const int64_t accepted = samples_sent_ + (int64_t)((queued_.size() - head_) / ch);  // samples taken so far
    int64_t skip = 0;
    if (start > accepted) {
        queued_.resize(queued_.size() + (size_t)(start - accepted) * ch, 0.0f);  // a gap: silence
    } else if (start < accepted) {
        skip = accepted - start;  // already taken
        if (skip >= (int64_t)frames) return RK_OK;
    }
    const size_t values = (frames - (size_t)skip) * ch;
    const size_t at = queued_.size();
    queued_.resize(at + values);
    const auto* src = static_cast<const uint8_t*>(data) + (size_t)skip * ch * bytes_per_sample(f);
    audio_to_float(src, f, values, queued_.data() + at);
    return drain_audio(false);
}

int64_t Export::video_samples() const {
    if (spec_.fps.num <= 0) return 0;
    return (int64_t)std::llround((double)frames_sent_ * spec_.sample_rate * spec_.fps.den / spec_.fps.num);
}

rk_result Export::drain_audio(bool all) {
    const size_t ch = (size_t)spec_.channels;
    int64_t n = (int64_t)((queued_.size() - head_) / ch);
    // Audio goes to the core no more than about a second ahead of the video: AE may render
    // a comp's sound long before its frames, and the muxer would then write audio far from
    // its video (see the audio pacing in plugin/src/render.cpp).
    if (!all && spec_.video) n = std::min(n, video_samples() + spec_.sample_rate - samples_sent_);
    if (n <= 0) return RK_OK;
    rk_result r = push_floats(queued_.data() + head_, n);
    head_ += (size_t)n * ch;
    if (head_ == queued_.size()) {
        queued_.clear();
        head_ = 0;
    } else if (head_ > queued_.size() / 2) {  // drop what was sent without moving it every frame
        queued_.erase(queued_.begin(), queued_.begin() + (ptrdiff_t)head_);
        head_ = 0;
    }
    return r;
}

rk_result Export::finish() {
    std::unique_lock lk(mu_);
    if (!ex_) return RK_E_INVALID_ARG;
    if (finished_) return RK_OK;
    rk_result r = spec_.audio ? drain_audio(true) : RK_OK;
    // Audio as long as the video (AE's last chunk can end short of the last frame), and
    // silence for a scene that needs audio when AE's output module has it switched off.
    if (r == RK_OK && spec_.audio && spec_.video && video_samples() > samples_sent_)
        r = push_silence(video_samples() - samples_sent_);
    finished_ = true;
    if (r == RK_OK) r = fail(f_.finish(ex_));
    else if (f_.cancel) f_.cancel(ex_);
    return r;
}

std::string depth_advice(int bits, bool deep, bool alpha) {
    if (bits <= 0) return {};
    const bool has_alpha = bits == 32 || bits == 64 || bits == 128;
    const bool is_deep = bits >= 48;
    std::string want;
    if (alpha && !has_alpha) want = "an alpha channel (\"+\")";
    if (deep && !is_deep) want += std::string(want.empty() ? "" : " and ") + "Trillions of Colors";
    if (want.empty()) return {};
    return "The scene needs " + want + ": set it in Depth, or press OK in Format Options.";
}

void Export::cancel() {
    // Not under mu_: a push may be blocked waiting for queue room, and cancel releases it.
    if (ex_ && f_.cancel) f_.cancel(ex_);
}

}  // namespace rfx::ae
