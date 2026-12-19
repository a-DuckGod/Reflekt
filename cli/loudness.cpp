#include "loudness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>

namespace loudness {

namespace {
constexpr double kPi = 3.14159265358979323846;

uint32_t le32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t le16(const unsigned char* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

struct Biquad {
    double b0, b1, b2, a1, a2;
    double z1 = 0, z2 = 0;
    double run(double x) {  // transposed direct form II
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// The K-weighting filter's two stages for any sample rate (the same design as libebur128).
void k_weighting(int rate, Biquad& shelf, Biquad& highpass) {
    double f0 = 1681.974450955533, g = 3.999843853973347, q = 0.7071752369554196;
    double k = std::tan(kPi * f0 / rate);
    const double vh = std::pow(10.0, g / 20.0), vb = std::pow(vh, 0.4996667741545416);
    double a0 = 1.0 + k / q + k * k;
    shelf = {(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
             2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0};
    f0 = 38.13547087602444;
    q = 0.5003270373238773;
    k = std::tan(kPi * f0 / rate);
    a0 = 1.0 + k / q + k * k;
    highpass = {1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0};
}
}  // namespace

std::optional<Audio> read_wav(const std::filesystem::path& path, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "cannot open the decoded audio";
        return std::nullopt;
    }
    std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) {
        err = "the decoded audio isn't a WAV file";
        return std::nullopt;
    }
    int format = 0, channels = 0, rate = 0, bits = 0;
    const unsigned char* data = nullptr;
    size_t data_size = 0;
    for (size_t pos = 12; pos + 8 <= b.size();) {
        const unsigned char* c = b.data() + pos;
        size_t size = le32(c + 4);
        const size_t avail = b.size() - pos - 8;
        if (size > avail) size = avail;  // a stream that never went back to fill in the sizes
        if (std::memcmp(c, "fmt ", 4) == 0 && size >= 16) {
            format = le16(c + 8);
            channels = le16(c + 10);
            rate = (int)le32(c + 12);
            bits = le16(c + 22);
            if (format == 0xFFFE && size >= 26) format = le16(c + 8 + 24);  // the sub-format's first two bytes
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = c + 8;
            data_size = size;
        }
        pos += 8 + size + (size & 1);
    }
    if (!data || channels <= 0 || rate <= 0 || (format != 1 && format != 3)) {
        err = "unsupported WAV layout";
        return std::nullopt;
    }
    if (!((format == 1 && (bits == 16 || bits == 24 || bits == 32)) || (format == 3 && (bits == 32 || bits == 64)))) {
        err = "unsupported WAV sample size";
        return std::nullopt;
    }
    const int bytes = bits / 8;
    Audio a;
    a.sample_rate = rate;
    const size_t frames = data_size / ((size_t)bytes * channels);
    a.channels.assign(channels, std::vector<float>(frames));
    const unsigned char* p = data;
    for (size_t i = 0; i < frames; ++i)
        for (int ch = 0; ch < channels; ++ch, p += bytes) {
            double v = 0;
            if (format == 3 && bytes == 4) {
                float x;
                std::memcpy(&x, p, 4);
                v = x;
            } else if (format == 3) {
                double x;
                std::memcpy(&x, p, 8);
                v = x;
            } else if (bytes == 2) {
                v = (int16_t)le16(p) / 32768.0;
            } else if (bytes == 3) {
                int32_t x = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
                v = x / 8388608.0;
            } else {
                v = (int32_t)le32(p) / 2147483648.0;
            }
            a.channels[ch][i] = (float)v;
        }
    return a;
}

double integrated_lufs(const Audio& a) {
    const int nch = (int)a.channels.size();
    if (nch == 0 || a.sample_rate < 10) return -HUGE_VAL;
    size_t n = a.channels[0].size();
    for (int ch = 1; ch < nch; ++ch) n = std::min(n, a.channels[ch].size());
    const size_t step = (size_t)a.sample_rate / 10;  // 100 ms: blocks of 400 ms overlap by 75 %
    if (n < step * 4) return -HUGE_VAL;
    // Mean square of the K-weighted signal per 100 ms step and channel.
    std::vector<std::vector<double>> steps(nch, std::vector<double>(n / step));
    for (int ch = 0; ch < nch; ++ch) {
        Biquad s{}, h{};
        k_weighting(a.sample_rate, s, h);
        for (size_t i = 0; i < steps[ch].size() * step; ++i) {
            const double y = h.run(s.run(a.channels[ch][i]));
            steps[ch][i / step] += y * y;
        }
    }
    auto weight = [&](int ch) { return nch == 6 && ch == 3 ? 0.0 : nch == 6 && ch >= 4 ? 1.41 : 1.0; };
    std::vector<double> power;  // per 400 ms block, weighted sum of the channels' mean squares
    for (size_t b = 0; b + 4 <= steps[0].size(); ++b) {
        double sum = 0;
        for (int ch = 0; ch < nch; ++ch) sum += weight(ch) * (steps[ch][b] + steps[ch][b + 1] + steps[ch][b + 2] + steps[ch][b + 3]) / (4.0 * step);
        power.push_back(sum);
    }
    auto lufs = [](double p) { return p > 0 ? -0.691 + 10.0 * std::log10(p) : -HUGE_VAL; };
    double sum = 0;
    size_t count = 0;
    for (double p : power)
        if (lufs(p) > -70.0) sum += p, ++count;
    if (count == 0) return -HUGE_VAL;
    const double relative_gate = lufs(sum / count) - 10.0;
    sum = 0;
    count = 0;
    for (double p : power)
        if (lufs(p) > -70.0 && lufs(p) > relative_gate) sum += p, ++count;
    return count ? lufs(sum / count) : -HUGE_VAL;
}

}  // namespace loudness
