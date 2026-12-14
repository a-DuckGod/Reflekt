// Integrated loudness (ITU-R BS.1770-4 / EBU R128, in LUFS) of a WAV file, so the self-test
// can check that "even out loudness" reached its target without the ffmpeg program.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace loudness {

struct Audio {
    int sample_rate = 0;
    std::vector<std::vector<float>> channels;  // planar, -1..1
};

// Reads a 16/24/32-bit integer or 32/64-bit float PCM WAV (plain or WAVE_FORMAT_EXTENSIBLE).
std::optional<Audio> read_wav(const std::filesystem::path& path, std::string& err);

// Gated integrated loudness in LUFS; -70 or below means silence. Channels 0-2 weigh 1.0, the
// fourth of six (LFE) nothing, and the 5.1 surrounds 1.41, as BS.1770 says.
double integrated_lufs(const Audio& a);

}  // namespace loudness
