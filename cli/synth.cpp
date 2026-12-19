#include "synth.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace synth {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Pattern in normalised RGB: horizontal hue ramp, vertical luma ramp (static
// background), a white bar moving 1/64th of the width per frame, and a 16-bit
// frame counter strip along the top. n < 0 renders the background only.
void rgb_at(const rk_stream_info& in, int64_t n, int x, int y, float& r, float& g, float& b) {
    float fx = (float)x / in.width, fy = (float)y / in.height;
    r = fx;
    g = 1.0f - fy;
    b = 0.5f + 0.5f * std::sin((fx + fy) * 6.0f);
    if (n < 0) return;
    int bar = (int)((n * in.width / 64) % in.width);
    if (x >= bar && x < bar + in.width / 32) r = g = b = 1.0f;
    if (y < in.height / 16) {
        int bit = x * 16 / in.width;
        float v = ((n >> (15 - bit)) & 1) ? 0.9f : 0.1f;
        r = g = b = v;
    }
}

void to_ycbcr709(float r, float g, float b, float& y, float& cb, float& cr) {
    y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    cb = (b - y) / 1.8556f;
    cr = (r - y) / 1.5748f;
}

void layout(const rk_stream_info& in, VideoBuffer& buf) {
    const int w = in.width, h = in.height;
    switch (in.pixel_format) {
        case RK_PIX_BGRA8: buf.strides[0] = w * 4; break;
        case RK_PIX_BGRA16: buf.strides[0] = w * 8; break;
        case RK_PIX_BGRA32F: buf.strides[0] = w * 16; break;
        case RK_PIX_VUYA8: buf.strides[0] = w * 4; break;
        case RK_PIX_VUYA32F: buf.strides[0] = w * 16; break;
        default: {
            const int bps = in.pixel_format == RK_PIX_YUV420P8 ? 1 : 2;
            const int cw = (w + 1) / 2;
            buf.strides[0] = w * bps;
            buf.strides[1] = in.pixel_format == RK_PIX_P010 ? cw * 2 * bps : cw * bps;
            buf.strides[2] = in.pixel_format == RK_PIX_P010 ? 0 : cw * bps;
        }
    }
    const int chh = (h + 1) / 2;
    buf.planes[0].resize((size_t)buf.strides[0] * h);
    buf.planes[1].resize((size_t)buf.strides[1] * chh);
    buf.planes[2].resize((size_t)buf.strides[2] * chh);
}

// Renders rows [y0,y1) x cols [x0,x1) of frame n (x0, y0 even for 4:2:0).
void render(const rk_stream_info& in, int64_t n, VideoBuffer& buf, int x0, int x1, int y0, int y1) {
    switch (in.pixel_format) {
        case RK_PIX_BGRA8:
        case RK_PIX_BGRA16:
        case RK_PIX_BGRA32F: {
            int bpc = in.pixel_format == RK_PIX_BGRA8 ? 1 : in.pixel_format == RK_PIX_BGRA16 ? 2 : 4;
            for (int y = y0; y < y1; ++y) {
                uint8_t* row = buf.planes[0].data() + (size_t)y * buf.strides[0];
                for (int x = x0; x < x1; ++x) {
                    float r, g, b;
                    rgb_at(in, n, x, y, r, g, b);
                    float px[4] = {b, g, r, 1.0f};
                    for (int c = 0; c < 4; ++c) {
                        if (bpc == 1) row[x * 4 + c] = (uint8_t)(px[c] * 255 + 0.5f);
                        else if (bpc == 2) reinterpret_cast<uint16_t*>(row)[x * 4 + c] = (uint16_t)(px[c] * 32768 + 0.5f);
                        else reinterpret_cast<float*>(row)[x * 4 + c] = px[c];
                    }
                }
            }
            break;
        }
        case RK_PIX_VUYA8:
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    float r, g, b, Y, cb, cr;
                    rgb_at(in, n, x, y, r, g, b);
                    to_ycbcr709(r, g, b, Y, cb, cr);
                    uint8_t* p = buf.planes[0].data() + (size_t)y * buf.strides[0] + x * 4;
                    p[0] = (uint8_t)(128 + cr * 224 + 0.5f);
                    p[1] = (uint8_t)(128 + cb * 224 + 0.5f);
                    p[2] = (uint8_t)(16 + Y * 219 + 0.5f);
                    p[3] = 255;
                }
            break;
        case RK_PIX_VUYA32F:
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    float r, g, b, Y, cb, cr;
                    rgb_at(in, n, x, y, r, g, b);
                    to_ycbcr709(r, g, b, Y, cb, cr);
                    float* p = reinterpret_cast<float*>(buf.planes[0].data() + (size_t)y * buf.strides[0]) + x * 4;
                    p[0] = cr;
                    p[1] = cb;
                    p[2] = Y;
                    p[3] = 1.0f;
                }
            break;
        default: {
            const bool p010 = in.pixel_format == RK_PIX_P010;
            const int bps = in.pixel_format == RK_PIX_YUV420P8 ? 1 : 2;
            const float scale = bps == 1 ? 1.0f : 4.0f;
            auto put = [&](int plane, int x, int y, float v) {
                uint8_t* row = buf.planes[plane].data() + (size_t)y * buf.strides[plane];
                if (bps == 1) row[x] = (uint8_t)(v + 0.5f);
                else reinterpret_cast<uint16_t*>(row)[x] = (uint16_t)((uint16_t)(v + 0.5f) << (p010 ? 6 : 0));
            };
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    float r, g, b, Y, cb, cr;
                    rgb_at(in, n, x, y, r, g, b);
                    to_ycbcr709(r, g, b, Y, cb, cr);
                    put(0, x, y, (16 + Y * 219) * scale);
                    if ((x & 1) == 0 && (y & 1) == 0) {
                        if (p010) {
                            put(1, x, y / 2, (128 + cb * 224) * scale);
                            put(1, x + 1, y / 2, (128 + cr * 224) * scale);
                        } else {
                            put(1, x / 2, y / 2, (128 + cb * 224) * scale);
                            put(2, x / 2, y / 2, (128 + cr * 224) * scale);
                        }
                    }
                }
        }
    }
}
}  // namespace

void make_video_frame(const rk_stream_info& in, int64_t n, VideoBuffer& buf, rk_video_frame& out) {
    memset(&out, 0, sizeof out);
    out.struct_size = sizeof out;
    const int w = in.width, h = in.height;
    if (w <= 0 || h <= 0) return;
    // Background is rendered once per format/size and copied each frame; only
    // the moving bar and the counter strip are redrawn.
    if (buf.w != w || buf.h != h || buf.fmt != in.pixel_format) {
        layout(in, buf);
        render(in, -1, buf, 0, w, 0, h);
        for (int p = 0; p < 3; ++p) buf.background[p] = buf.planes[p];
        buf.w = w;
        buf.h = h;
        buf.fmt = in.pixel_format;
    } else {
        for (int p = 0; p < 3; ++p) memcpy(buf.planes[p].data(), buf.background[p].data(), buf.planes[p].size());
    }
    int bar = (int)((n * w / 64) % w) & ~1;
    int bar_end = bar + w / 32 + 2;
    if (bar_end > w) bar_end = w;
    render(in, n, buf, bar, bar_end, 0, h);
    render(in, n, buf, 0, w, 0, std::min(h, ((h / 16) + 1) & ~1));

    if (in.fps_num > 0 && in.timebase_num > 0)
        out.pts = n * ((int64_t)in.fps_den * in.timebase_den) / ((int64_t)in.fps_num * in.timebase_num);
    else
        out.pts = n;
    for (int p = 0; p < 3; ++p) {
        out.planes[p] = buf.planes[p].empty() ? nullptr : buf.planes[p].data();
        out.strides[p] = buf.strides[p];
    }
}

void make_audio(int channels, int sample_rate, int64_t first, int count, std::vector<std::vector<float>>& planes) {
    if (channels <= 0 || count <= 0 || sample_rate <= 0) {
        planes.clear();
        return;
    }
    planes.resize(channels);
    for (int c = 0; c < channels; ++c) {
        planes[c].resize(count);
        double f = 220.0 * (c + 1);
        for (int i = 0; i < count; ++i) planes[c][i] = (float)(0.2 * std::sin(2 * kPi * f * (double)(first + i) / sample_rate));
    }
}

}  // namespace synth
