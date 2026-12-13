// Multi-track audio from Premiere / Media Encoder.
//
// The exporter SDK has no call that renders one timeline track: an exporter only gets the
// sequence's audio master (Sequence Audio Suite). But the master can be Multichannel, up to
// 32 discrete channels (kPrAudioChannelType_MaxChannel), and the editor chooses which master
// channels each track feeds (track output channel assignment). So Reflekt asks Premiere for
// every master channel and splits them into host tracks, in pairs:
//
//   host track 0 = master channels 1-2, host track 1 = channels 3-4, ... (stereo)
//   an odd last channel is a mono track (channel 5 of a 5-channel master is track 2, mono)
//
// A scene input that wants "mix" then gets the pairs summed to stereo (a mono master stays
// mono). A scene that only wants "mix" gets Premiere's own mix in the channel layout chosen in
// the export settings, except from a Multichannel master: asked for stereo, Premiere hands over
// only master channels 1-2, so Reflekt folds every channel into the mix itself (fold()).
//
// Track mute and solo are Premiere's: the exporter SDK reports no track state, and the master
// Premiere renders for an exporter already leaves muted tracks out (and, with tracks soloed,
// keeps only those). Their channels arrive silent, so summing them adds nothing.
//
// No Premiere SDK types in here, so the tests build it without the SDK.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace rfx::audio_tracks {

constexpr int kMaxMasterChannels = 32;  // kMaxAudioChannelCount in the SDK

// Channels a host track has in a master of `master` channels: 2, 1 (odd last channel) or 0
// (the master has no channels for it). The mix (-1) is stereo, or mono for a mono master.
inline int channels_of(int track, int master) {
    if (master <= 0) return 0;
    if (track < 0) return master >= 2 ? 2 : 1;
    if (track >= kMaxMasterChannels / 2) return 0;
    const int first = 2 * track;
    if (first >= master) return 0;
    return first + 1 < master ? 2 : 1;
}

// First master channel (0-based) of a host track.
inline int first_channel(int track) { return track < 0 ? 0 : 2 * track; }

// FFmpeg layout name for a track's channel count.
inline const char* layout_of(int channels) { return channels == 1 ? "mono" : "stereo"; }

struct Plan {
    bool split = false;        // render the master as discrete channels and split it
    int master_channels = 0;   // how many channels to ask Premiere for (split mode)
    std::vector<int> inputs;   // host track of each audio input, in rk_export_desc order (-1 = mix)
    std::vector<int> missing;  // tracks the scene wants that the master has no channels for
    int mix_channels = 0;      // fold(): the mix's channels (1 or 2); 0 = channels_of(-1, master)
};

// Channels of the mix input of a plan.
inline int mix_channels_of(const Plan& p) { return p.mix_channels > 0 ? p.mix_channels : channels_of(-1, p.master_channels); }

// A scene that only wants the mix, from a Multichannel master of `master` channels, exported
// as `out_channels` (1 or 2): ask for every master channel and fold them into one mix input.
inline Plan fold(int master, int out_channels) {
    Plan p;
    p.split = true;
    p.master_channels = std::clamp(master, 1, kMaxMasterChannels);
    p.inputs = {-1};
    p.mix_channels = out_channels == 1 ? 1 : std::min(2, p.master_channels);
    return p;
}

// Whether a mix-only scene should fold: Premiere reports a Multichannel master of more than two
// channels and the export settings ask for mono or stereo (a 5.1 export is left to Premiere).
inline bool should_fold(bool multichannel_master, int master, int export_channels) {
    return multichannel_master && master > 2 && export_channels <= 2;
}

// `wanted`: the scene's host hints, audio.tracks (-1 = mix, n = host track n).
// `master`: channels in the sequence's audio master (kExportInfo_NumAudioChannels); 0 or
// less when Premiere doesn't say, in which case Reflekt asks for as many as the highest
// wanted track needs.
inline Plan plan(const std::vector<int>& wanted, int master) {
    Plan p;
    p.split = std::any_of(wanted.begin(), wanted.end(), [](int t) { return t >= 0; });
    if (!p.split) {
        p.inputs = {-1};
        return p;
    }
    if (master <= 0) {
        int top = 0;
        for (int t : wanted) top = std::max(top, t);
        master = 2 * (top + 1);
    }
    p.master_channels = std::clamp(master, 1, kMaxMasterChannels);
    for (int t : wanted) {
        const int track = t < 0 ? -1 : t;
        if (std::find(p.inputs.begin(), p.inputs.end(), track) != p.inputs.end() ||
            std::find(p.missing.begin(), p.missing.end(), track) != p.missing.end())
            continue;
        if (channels_of(track, p.master_channels) > 0) p.inputs.push_back(track);
        else p.missing.push_back(track);
    }
    return p;
}

// The planes of host track `track` inside the master's planes: pointers only, no copy.
// Returns the number of planes written to `out` (0 for the mix, which needs mix()).
inline int planes_of(int track, const float* const* master, int master_channels, const float** out) {
    if (track < 0) return 0;
    const int n = channels_of(track, master_channels);
    for (int c = 0; c < n; ++c) out[c] = master[first_channel(track) + c];
    return n;
}

// The mix of a split master: left = sum of the even channels, right = sum of the odd ones; an
// odd last channel (a mono track) goes to both sides. A mono master is copied as is.
// `out` holds `out_channels` planes of at least `samples` floats: 2 (or 1 for a mono master) by
// default; 1 for a mono mix of a wider master, which is (left + right) / 2.
inline void mix(const float* const* master, int master_channels, size_t samples, float* const* out, int out_channels = 0) {
    if (master_channels <= 0) return;
    if (master_channels == 1) {
        std::copy(master[0], master[0] + samples, out[0]);
        if (out_channels == 2) std::copy(master[0], master[0] + samples, out[1]);
        return;
    }
    if (out_channels == 1) {
        std::fill(out[0], out[0] + samples, 0.0f);
        for (int c = 0; c < master_channels; ++c) {
            // Each channel lands on one side of the stereo mix, an odd last one on both.
            const float w = (c + 1 == master_channels && (master_channels & 1)) ? 1.0f : 0.5f;
            for (size_t i = 0; i < samples; ++i) out[0][i] += w * master[c][i];
        }
        return;
    }
    std::fill(out[0], out[0] + samples, 0.0f);
    std::fill(out[1], out[1] + samples, 0.0f);
    for (int c = 0; c < master_channels; ++c) {
        const float* src = master[c];
        const bool odd_last = c + 1 == master_channels && (master_channels & 1);
        if (odd_last || (c & 1) == 0)
            for (size_t i = 0; i < samples; ++i) out[0][i] += src[i];
        if (odd_last || (c & 1) == 1)
            for (size_t i = 0; i < samples; ++i) out[1][i] += src[i];
    }
}

// One line for the log, e.g. "8-channel master split into 4 tracks: mix (stereo), track 0
// (channels 1-2), track 1 (channels 3-4), track 2 (channels 5-6)".
inline std::string describe(const Plan& p) {
    if (!p.split) return "the sequence mix";
    if (p.mix_channels > 0)
        return std::to_string(p.master_channels) + "-channel master folded into the " + layout_of(p.mix_channels) + " mix";
    std::string s = std::to_string(p.master_channels) + "-channel master split into " + std::to_string(p.inputs.size()) +
                    (p.inputs.size() == 1 ? " track" : " tracks");
    const char* sep = ": ";
    for (int t : p.inputs) {
        s += sep;
        sep = ", ";
        if (t < 0) {
            s += std::string("mix (") + layout_of(channels_of(-1, p.master_channels)) + ")";
            continue;
        }
        const int first = first_channel(t) + 1;
        s += "track " + std::to_string(t) +
             (channels_of(t, p.master_channels) == 2 ? " (channels " + std::to_string(first) + "-" + std::to_string(first + 1) + ")"
                                                     : " (channel " + std::to_string(first) + ", mono)");
    }
    if (!p.missing.empty()) {
        s += "; no master channels for track";
        s += p.missing.size() == 1 ? " " : "s ";
        for (size_t i = 0; i < p.missing.size(); ++i) s += (i ? ", " : "") + std::to_string(p.missing[i]);
    }
    return s;
}

}  // namespace rfx::audio_tracks
