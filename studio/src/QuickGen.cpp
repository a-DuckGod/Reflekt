#include "QuickGen.h"

#include <QCoreApplication>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace studio {

QuickSettings QuickSettings::fromJson(const QJsonObject& q) {
    QuickSettings s;
    s.platform = q.value("platform").toString(s.platform);
    s.quality = q.value("quality").toInt(s.quality);
    s.speedVsSize = q.value("speedVsSize").toInt(s.speedVsSize);
    s.hdr = q.value("hdr").toString(s.hdr);
    s.preferHardware = q.value("preferHardware").toBool(s.preferHardware);
    s.audio = q.value("audio").toString(s.audio);
    s.codec = q.value("codec").toString(s.codec);
    s.resolution = q.value("resolution").toInt(s.resolution);
    s.fps = q.value("fps").toInt(s.fps);
    s.container = q.value("container").toString(s.container);
    s.videoMbps = q.value("videoMbps").toInt(s.videoMbps);
    // null or missing: the platform's default (scenes saved before size targets have null)
    if (q.value("targetSizeMB").isDouble()) s.targetSizeMB = q.value("targetSizeMB").toInt();
    s.loudness = q.value("loudness").toString(s.loudness);
    // Values can come from the scene assistant or a hand-edited file: keep them in range.
    if (s.audio != "standard" && s.audio != "high" && s.audio != "lossless") s.audio = "auto";
    if (!quickPlatforms().contains(s.platform)) s.platform = "youtube";
    if (s.hdr != "pq" && s.hdr != "hlg") s.hdr = "off";
    s.quality = std::clamp(s.quality, 0, 100);
    s.speedVsSize = std::clamp(s.speedVsSize, 0, 100);
    if (!QStringList{"h264", "hevc", "av1", "prores"}.contains(s.codec)) s.codec = "auto";
    if (!QList<int>{2160, 1440, 1080, 720, 480}.contains(s.resolution)) s.resolution = 0;
    if (!QList<int>{24, 25, 30, 50, 60}.contains(s.fps)) s.fps = 0;
    if (!QStringList{"mp4", "mkv", "mov"}.contains(s.container)) s.container = "auto";
    s.videoMbps = s.videoMbps <= 0 ? 0 : std::clamp(s.videoMbps, 1, 200);
    if (s.targetSizeMB > 4000) s.targetSizeMB = 4000;  // FAT32's 4 GB file limit
    if (!QStringList{"youtube", "podcast", "broadcast"}.contains(s.loudness)) s.loudness = "off";
    return s;
}

QJsonObject QuickSettings::toJson(bool detached) const {
    return {{"platform", platform}, {"quality", quality}, {"speedVsSize", speedVsSize}, {"hdr", hdr},
            {"preferHardware", preferHardware}, {"audio", audio}, {"codec", codec}, {"resolution", resolution}, {"fps", fps},
            {"container", container}, {"videoMbps", videoMbps},
            {"targetSizeMB", targetSizeMB >= 0 ? QJsonValue(targetSizeMB) : QJsonValue(QJsonValue::Null)}, {"loudness", loudness},
            {"detached", detached}};
}

QStringList quickPlatforms() {
    return {"youtube", "twitch-archive", "discord", "vertical-shorts", "gameplay-archive", "master-intermediate", "audio-master"};
}

QString quickPlatformName(const QString& id) {
    if (id == "youtube") return QCoreApplication::translate("Quick", "YouTube");
    if (id == "twitch-archive") return QCoreApplication::translate("Quick", "Twitch / stream archive");
    if (id == "discord") return QCoreApplication::translate("Quick", "Discord (small file)");
    if (id == "vertical-shorts") return QCoreApplication::translate("Quick", "Shorts / TikTok / Reels");
    if (id == "gameplay-archive") return QCoreApplication::translate("Quick", "Gameplay archive");
    if (id == "master-intermediate") return QCoreApplication::translate("Quick", "Master / intermediate");
    if (id == "audio-master") return QCoreApplication::translate("Quick", "Audio only");
    return id;
}

namespace {

QJsonObject node(const QString& id, const QString& type, const QString& label, double x, double y, const QJsonObject& data) {
    return {{"id", id}, {"type", type}, {"label", label}, {"position", QJsonObject{{"x", x}, {"y", y}}}, {"data", data}};
}
QJsonObject link(const QString& a, const QString& b, const QString& pin) {
    return {{"from", QJsonObject{{"node", a}, {"pin", "out"}}}, {"to", QJsonObject{{"node", b}, {"pin", pin}}}};
}

// 0..100 quality -> constant-quality value (lower = better). 80 -> 19, 100 -> 16, 0 -> 32.
int cqFor(int quality) { return int(std::lround(32.0 - quality * 0.16)); }
// 0 fastest .. 100 smallest -> NVENC p1..p7.
QString nvPreset(int speed) { return "p" + QString::number(1 + int(std::lround(speed * 0.06))); }
// 0 fastest .. 100 smallest -> AMF quality preset (it has only three).
QString amfQuality(int speed) { return speed < 34 ? "speed" : speed < 67 ? "balanced" : "quality"; }
// 0 fastest .. 100 smallest -> QSV preset names (veryfast .. veryslow).
QString qsvPreset(int speed) {
    static const char* names[] = {"veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
    return names[std::clamp(int(std::lround(speed * 0.06)), 0, 6)];
}
QString qp(int v) { return QString::number(std::clamp(v, 0, 51)); }

// "Using your NVIDIA graphics card (NVENC HEVC)." for a hardware encoder name.
QString hardwareNote(const QString& enc) {
    const QString codec = enc.startsWith("hevc") ? "HEVC" : enc.startsWith("av1") ? "AV1" : "H.264";
    if (enc.endsWith("_nvenc")) return QCoreApplication::translate("Quick", "Using your NVIDIA graphics card (NVENC %1).").arg(codec);
    if (enc.endsWith("_amf")) return QCoreApplication::translate("Quick", "Using your AMD graphics card (AMF %1).").arg(codec);
    return QCoreApplication::translate("Quick", "Using your Intel graphics (Quick Sync %1).").arg(codec);
}

// 0 fastest .. 100 smallest -> x264/x265 preset names.
QString swPreset(int speed) {
    static const char* names[] = {"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
    return names[std::clamp(int(std::lround(speed * 0.08)), 0, 8)];
}

}  // namespace

QuickResult generateQuick(const QuickSettings& s, const QSet<QString>& have) {
    QuickResult r;
    QJsonArray nodes, links;
    const bool hdr = s.hdr == "pq" || s.hdr == "hlg";
    const bool audioOnly = s.platform == "audio-master";
    const bool hw = s.preferHardware;

    // ---- choose the video codec family ----
    enum class Fam { HEVC, H264, AV1, ProRes } fam = Fam::HEVC;
    if (s.platform == "twitch-archive" || s.platform == "discord" || s.platform == "vertical-shorts") fam = Fam::H264;
    if (s.platform == "master-intermediate") fam = Fam::ProRes;
    if (s.codec == "h264") fam = Fam::H264;
    else if (s.codec == "hevc") fam = Fam::HEVC;
    else if (s.codec == "av1") fam = Fam::AV1;
    else if (s.codec == "prores") fam = Fam::ProRes;
    if (!audioOnly && fam == Fam::AV1 && !have.contains("av1_nvenc") && !have.contains("av1_amf") && !have.contains("av1_qsv") && !have.contains("libsvtav1")) {
        fam = Fam::HEVC;
        r.notes << QCoreApplication::translate("Quick", "No AV1 encoder works on this PC, so HEVC is used instead.");
    }
    if (hdr && fam == Fam::H264) {
        fam = Fam::HEVC;
        r.notes << QCoreApplication::translate("Quick", "HDR needs 10-bit HEVC, so HEVC is used instead of H.264.");
    }

    QJsonObject venc;
    QString vencName;
    if (!audioOnly) {
        const int cq = cqFor(s.quality) - (s.platform == "gameplay-archive" ? 3 : 0);
        if (fam == Fam::ProRes) {
            int profile = s.quality >= 90 ? 3 : s.quality >= 60 ? 2 : s.quality >= 30 ? 1 : 0;
            if (s.targetSizeMB > 0) r.notes << QCoreApplication::translate("Quick", "ProRes can't aim at a file size, so the size limit is left out.");
            vencName = "prores_ks";
            venc = {{"encoder", vencName}, {"media", "video"}, {"pixelFormat", "yuv422p10le"},
                    {"options", QJsonObject{{"profile", QString::number(profile)}, {"vendor", "apl0"}}}};
        } else {
            const bool hevc = fam == Fam::HEVC, av1 = fam == Fam::AV1;
            // GPU encoders in order of preference; each only when it actually runs here.
            const QString base = av1 ? "av1" : hevc ? "hevc" : "h264";
            const QStringList hwNames{base + "_nvenc", base + "_amf", base + "_qsv"};
            QString hwName;
            for (const QString& n : hwNames)
                if (have.contains(n)) { hwName = n; break; }
            const QString swName = av1 ? "libsvtav1" : hevc ? "libx265" : "libx264";
            if (hw && !hwName.isEmpty()) {
                vencName = hwName;
                r.notes << hardwareNote(hwName);
            } else if (have.contains(swName)) {
                vencName = swName;
                if (hw) r.notes << QCoreApplication::translate("Quick", "No usable graphics card encoder found; using the processor (%1).").arg(swName);
            } else if (!hwName.isEmpty()) {
                vencName = hwName;  // no CPU encoder in this FFmpeg: the GPU even when not preferred
                r.notes << hardwareNote(hwName);
            } else {
                vencName = hevc || av1 ? "libsvtav1" : "libopenh264";
                r.notes << QCoreApplication::translate("Quick", "Neither a graphics card encoder nor %1 is available; using %2.").arg(swName, vencName);
            }
            QJsonObject g{{"g", 120}};
            if (vencName != "libsvtav1") g["bf"] = 3;  // SVT-AV1 builds its own hierarchy; it has no B-frame count
            QJsonObject o;
            const bool nv = vencName.endsWith("_nvenc"), amf = vencName.endsWith("_amf"), qsv = vencName.endsWith("_qsv");
            // A size ceiling takes precedence over platform rates and any saved manual bitrate.
            const int target = s.effectiveTargetMB();
            const bool twitchCbr = s.platform == "twitch-archive" && target == 0;
            if (nv) {
                o["preset"] = nvPreset(s.speedVsSize);
                if (twitchCbr) {
                    o["rc"] = "cbr";
                    g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M";
                } else {
                    o["rc"] = "vbr";
                    o["cq"] = QString::number(cq);
                    o["spatial-aq"] = "1";
                    o["temporal-aq"] = "1";
                }
                if (!av1) o["profile"] = hevc ? "main10" : "high";
            } else if (amf) {
                // Constant QP rather than QVBR: its scale is the same as NVENC's CQ (lower = better),
                // so the quality slider means the same thing on every vendor.
                o["usage"] = "transcoding";
                o["quality"] = amfQuality(s.speedVsSize);
                if (twitchCbr) {
                    o["rc"] = "cbr";
                    g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M";
                } else {
                    o["rc"] = "cqp";
                    o["qp_i"] = qp(cq - 1);
                    o["qp_p"] = qp(cq + 1);
                    if (!hevc && !av1) o["qp_b"] = qp(cq + 3);  // hevc_amf and av1_amf have no B-frame QP
                }
                if (!av1) o["profile"] = hevc ? "main10" : "high";
            } else if (qsv) {
                o["preset"] = qsvPreset(s.speedVsSize);
                if (twitchCbr) { g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M"; }
                else o["global_quality"] = qp(cq);  // ICQ: constant quality, same scale as CQ
                if (!av1) o["profile"] = hevc ? "main10" : "high";
            } else if (vencName == "libx264" || vencName == "libx265") {
                o["preset"] = swPreset(s.speedVsSize);
                if (twitchCbr) { g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M"; }
                else o["crf"] = QString::number(cq + (vencName == "libx265" ? 2 : 0));
            } else if (vencName == "libsvtav1") {
                o["preset"] = QString::number(std::clamp(12 - int(std::lround(s.speedVsSize * 0.08)), 2, 12));
                o["crf"] = QString::number(cq + 10);
            }
            // QSV leaves ICQ for a bitrate mode as soon as a maxrate is set: no cap there.
            if (s.platform == "youtube" && !qsv) { g["maxrate"] = "60M"; g["bufsize"] = "120M"; }
            if (s.platform == "discord" && target == 0) {
                int kbps = 600 + s.quality * 14;  // 0.6 .. 2 Mb/s
                o.remove("cq"); o.remove("crf"); o.remove("global_quality");
                o.remove("qp_i"); o.remove("qp_p"); o.remove("qp_b");
                if (amf) o["rc"] = "vbr_peak";
                g["bitrate"] = QString::number(kbps) + "k";
                g["maxrate"] = QString::number(int(kbps * 1.1)) + "k";
                g["bufsize"] = QString::number(kbps * 2) + "k";
            }
            if (s.videoMbps > 0 && target == 0) {
                // A set average bitrate instead of constant quality: predictable size, peaks allowed 1.5x.
                o.remove("cq"); o.remove("crf"); o.remove("global_quality");
                o.remove("qp_i"); o.remove("qp_p"); o.remove("qp_b");
                if (nv) o["rc"] = "vbr";
                if (amf) o["rc"] = "vbr_peak";
                g["bitrate"] = QString::number(s.videoMbps) + "M";
                g["maxrate"] = QString::number(s.videoMbps * 3 / 2) + "M";
                g["bufsize"] = QString::number(s.videoMbps * 2) + "M";
            }
            // SVT-AV1 refuses a max rate outside CRF mode ("capped CRF" is fine).
            if (vencName == "libsvtav1" && g.contains("bitrate")) g.remove("maxrate");
            if (target > 0) {
                // The core caps CQ/CRF using the export length. AMF and QSV need bitrate modes.
                g.remove("bitrate"); g.remove("maxrate"); g.remove("bufsize");
                if (amf && o.value("rc") == "cqp") {
                    o["rc"] = "vbr_peak";
                    o.remove("qp_i"); o.remove("qp_p"); o.remove("qp_b");
                }
                if (qsv) o.remove("global_quality");
                g["targetSizeMB"] = target;
                r.notes << QCoreApplication::translate("Quick", "Never larger than %1 MB, and never larger than it needs to be for this quality.").arg(target);
            }
            const bool tenBit = (hevc || av1) && vencName != "libopenh264";
            // The GPU encoders take 10-bit as P010; QSV takes no planar YUV at all.
            const bool gpu = nv || amf || qsv;
            venc = {{"encoder", vencName}, {"media", "video"}, {"pixelFormat", tenBit ? (gpu ? "p010le" : "yuv420p10le") : (qsv ? "nv12" : "yuv420p")},
                    {"global", g}, {"options", o}};
            if (s.hdr == "pq")
                venc["sideData"] = QJsonObject{
                    {"masteringDisplay", QJsonObject{{"r", QJsonArray{0.68, 0.32}}, {"g", QJsonArray{0.265, 0.69}}, {"b", QJsonArray{0.15, 0.06}},
                                                     {"whitePoint", QJsonArray{0.3127, 0.329}}, {"minLuminance", 0.0001}, {"maxLuminance", 1000}}},
                    {"contentLight", QJsonObject{{"maxCLL", 1000}, {"maxFALL", 400}}}};
        }
    }

    // ---- nodes ----
    double x = 0;
    if (!audioOnly) {
        QJsonObject vin{{"colorRange", "tv"}, {"alpha", "drop"}};
        if (s.hdr == "pq") { vin["colorSpace"] = "bt2020nc"; vin["colorPrimaries"] = "bt2020"; vin["colorTransfer"] = "smpte2084"; }
        else if (s.hdr == "hlg") { vin["colorSpace"] = "bt2020nc"; vin["colorPrimaries"] = "bt2020"; vin["colorTransfer"] = "arib-std-b67"; }
        else { vin["colorSpace"] = "bt709"; vin["colorPrimaries"] = "bt709"; vin["colorTransfer"] = "bt709"; }
        nodes.append(node("vin", "input.video", QCoreApplication::translate("Quick", "Video"), 0, 0, vin));
        QString prev = "vin";
        x = 240;
        auto addFilter = [&](const QString& id, const QJsonObject& data) {
            nodes.append(node(id, "filter", data["filter"].toString(), x, 0, data));
            links.append(link(prev, id, "in"));
            prev = id;
            x += 240;
        };
        const int height = s.resolution > 0 ? s.resolution : s.platform == "discord" ? 720 : 0;
        if (s.platform == "vertical-shorts") {
            // 9:16: the chosen resolution is the short side (1080 -> 1080x1920).
            const int w = s.resolution > 0 ? s.resolution : 1080;
            addFilter("vcrop", {{"filter", "crop"}, {"media", "video"}, {"options", QJsonObject{{"w", "min(iw\\,ih*9/16)"}, {"h", "ih"}}}});
            addFilter("vscale", {{"filter", "scale"}, {"media", "video"},
                                 {"options", QJsonObject{{"w", QString::number(w)}, {"h", QString::number(w * 16 / 9 / 2 * 2)}, {"flags", "lanczos"}}}});
        } else if (height > 0) {
            addFilter("vscale", {{"filter", "scale"}, {"media", "video"}, {"options", QJsonObject{{"w", "-2"}, {"h", QString::number(height)}, {"flags", "lanczos"}}}});
        }
        if (s.fps > 0)
            addFilter("vfps", {{"filter", "fps"}, {"media", "video"}, {"options", QJsonObject{{"fps", QString::number(s.fps)}}}});
        nodes.append(node("venc", "encoder", vencName, x, 0, venc));
        links.append(link(prev, "venc", "in"));
    }

    QJsonObject aenc;
    QString container;
    if (s.platform == "master-intermediate") {
        aenc = {{"encoder", "pcm_s24le"}, {"media", "audio"}, {"sampleRate", 48000}};
        container = "mov";
    } else if (audioOnly) {
        aenc = {{"encoder", "flac"}, {"media", "audio"}, {"sampleRate", 48000}, {"sampleFormat", "s32"}};
        container = "flac";
    } else {
        container = s.platform == "gameplay-archive" ? "matroska" : "mp4";
        if (s.container == "mkv") container = "matroska";
        else if (s.container == "mp4") container = "mp4";
        else if (s.container == "mov") container = "mov";
        if (fam == Fam::ProRes && container == "mp4") container = "mov";  // MP4 can't hold ProRes
        if (s.audio == "lossless") {
            // MP4 holds ALAC (what Apple devices and editors read); MKV holds FLAC. Both 24-bit.
            if (container == "matroska")
                aenc = {{"encoder", "flac"}, {"media", "audio"}, {"sampleRate", 48000}, {"channelLayout", "stereo"}, {"sampleFormat", "s32"}};
            else
                aenc = {{"encoder", "alac"}, {"media", "audio"}, {"sampleRate", 48000}, {"channelLayout", "stereo"}, {"sampleFormat", "s32p"}};
            if (s.platform == "discord") r.notes << QCoreApplication::translate("Quick", "Lossless audio makes this file much larger.");
        } else {
            QString br = s.audio == "standard" ? "160k" : s.audio == "high" ? "320k"
                       : s.platform == "discord" ? "96k" : s.platform == "twitch-archive" ? "160k" : s.platform == "vertical-shorts" ? "256k" : "320k";
            aenc = {{"encoder", "aac"}, {"media", "audio"}, {"sampleRate", 48000}, {"channelLayout", "stereo"}, {"global", QJsonObject{{"bitrate", br}}}};
        }
    }
    nodes.append(node("ain", "input.audio", QCoreApplication::translate("Quick", "Audio"), 0, 180, QJsonObject{{"tracks", "mix"}}));
    QString aprev = "ain";
    double ax = 240;
    if (s.loudness != "off" && s.platform != "master-intermediate") {
        // One-pass loudnorm: it evens out the level as it goes (a 3 s look-ahead) and works at
        // 192 kHz inside; the encoder's aformat brings the rate back down.
        const QString lufs = s.loudness == "youtube" ? "-14" : s.loudness == "podcast" ? "-16" : "-23";
        nodes.append(node("aloud", "filter", QCoreApplication::translate("Quick", "Loudness"), ax, 180,
                          QJsonObject{{"filter", "loudnorm"}, {"media", "audio"},
                                      {"options", QJsonObject{{"I", lufs}, {"TP", "-1"}, {"LRA", s.loudness == "broadcast" ? "15" : "11"}}}}));
        links.append(link(aprev, "aloud", "in"));
        aprev = "aloud";
        ax += 240;
        r.notes << QCoreApplication::translate("Quick", "The sound is evened out to %1 LUFS.").arg(QString(lufs).replace('-', QChar(0x2212)));
    } else if (s.loudness != "off") {
        r.notes << QCoreApplication::translate("Quick", "A master keeps the mix as it is, so the loudness setting is left out.");
    }
    nodes.append(node("aenc", "encoder", aenc["encoder"].toString(), ax, 180, aenc));
    links.append(link(aprev, "aenc", "in"));

    QJsonObject mux{{"format", container}, {"chapters", "markers"}};
    if (container == "mp4" || container == "mov") mux["options"] = QJsonObject{{"movflags", "+faststart"}};
    const double mx = std::max({x, ax, 240.0}) + 260;
    nodes.append(node("mux", "muxer", container, mx, 90, mux));
    nodes.append(node("out", "output.file", QCoreApplication::translate("Quick", "File"), mx + 240, 90, QJsonObject{{"filename", "{host_path}"}}));
    int pin = 0;
    if (!audioOnly) links.append(link("venc", "mux", "in" + QString::number(pin++)));
    links.append(link("aenc", "mux", "in" + QString::number(pin++)));
    links.append(link("mux", "out", "in"));

    r.scene = {{"nodes", nodes}, {"links", links}, {"quick", s.toJson(false)}};
    return r;
}

}  // namespace studio
