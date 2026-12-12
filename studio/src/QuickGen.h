// Quick mode: plain-language settings -> a complete, valid scene graph.
// The graph stays the source of truth; the "quick" block only records the intent.
#pragma once

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

namespace studio {

struct QuickSettings {
    QString platform = "youtube";  // youtube | twitch-archive | discord | vertical-shorts | gameplay-archive | master-intermediate | audio-master
    int quality = 80;              // 0..100
    int speedVsSize = 30;          // 0 = fastest encode .. 100 = smallest file
    QString hdr = "off";           // off | pq | hlg
    bool preferHardware = true;
    QString audio = "auto";        // auto (per platform) | standard | high | lossless
    // Custom-preset choices on top of the platform's defaults ("auto"/0 = what the platform does).
    QString codec = "auto";        // auto | h264 | hevc | av1 | prores
    int resolution = 0;            // output height: 0 (platform default) | 2160 | 1440 | 1080 | 720 | 480
    int fps = 0;                   // 0 (as the sequence) | 24 | 25 | 30 | 50 | 60
    QString container = "auto";    // auto | mp4 | mkv | mov
    int videoMbps = 0;             // 0 = constant quality (the quality slider); else a target average bitrate
    // The most the file may weigh, in MB: -1 = the platform's default (10 MB for Discord, the
    // free upload limit; none elsewhere), 0 = no limit. The core sets the bitrate from the
    // export's length when the export starts. Takes precedence over videoMbps.
    int targetSizeMB = -1;
    // Evens out the sound with FFmpeg's loudnorm: off | youtube (-14 LUFS, also Spotify and most
    // streaming) | podcast (-16 LUFS) | broadcast (-23 LUFS, EBU R128). Not for master-intermediate.
    QString loudness = "off";
    int effectiveTargetMB() const { return targetSizeMB >= 0 ? targetSizeMB : platform == "discord" ? 10 : 0; }

    static QuickSettings fromJson(const QJsonObject& q);
    QJsonObject toJson(bool detached) const;
};

struct QuickResult {
    QJsonObject scene;       // nodes + links + quick block (caller keeps id/name/description)
    QStringList notes;       // human-readable choices made ("Using your NVIDIA graphics card (NVENC HEVC).")
};

// availableEncoders: names that exist AND are usable on this machine. With preferHardware
// the GPU encoders are tried in the order NVIDIA (NVENC), AMD (AMF), Intel (QSV).
QuickResult generateQuick(const QuickSettings& s, const QSet<QString>& availableEncoders);

// Platform ids with display names, in UI order.
QStringList quickPlatforms();
QString quickPlatformName(const QString& id);

}  // namespace studio
