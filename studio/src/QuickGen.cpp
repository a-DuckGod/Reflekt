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
    return s;
}

QJsonObject QuickSettings::toJson(bool detached) const {
    return {{"platform", platform}, {"quality", quality}, {"speedVsSize", speedVsSize}, {"hdr", hdr},
            {"preferHardware", preferHardware}, {"targetSizeMB", QJsonValue::Null}, {"detached", detached}};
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
    auto tr = [](const char* t) { return QCoreApplication::translate("Quick", t); };

    // ---- choose the video codec family ----
    enum class Fam { HEVC, H264, ProRes } fam = Fam::HEVC;
    if (s.platform == "twitch-archive" || s.platform == "discord" || s.platform == "vertical-shorts") fam = Fam::H264;
    if (s.platform == "master-intermediate") fam = Fam::ProRes;
    if (hdr && fam == Fam::H264) {
        fam = Fam::HEVC;
        r.notes << tr("HDR needs 10-bit HEVC, so HEVC is used instead of H.264.");
    }

    QJsonObject venc;
    QString vencName;
    if (!audioOnly) {
        const int cq = cqFor(s.quality) - (s.platform == "gameplay-archive" ? 3 : 0);
        if (fam == Fam::ProRes) {
            int profile = s.quality >= 90 ? 3 : s.quality >= 60 ? 2 : s.quality >= 30 ? 1 : 0;
            vencName = "prores_ks";
            venc = {{"encoder", vencName}, {"media", "video"}, {"pixelFormat", "yuv422p10le"},
                    {"options", QJsonObject{{"profile", QString::number(profile)}, {"vendor", "apl0"}}}};
        } else {
            const bool hevc = fam == Fam::HEVC;
            QString hwName = hevc ? "hevc_nvenc" : "h264_nvenc";
            QString swName = hevc ? "libx265" : "libx264";
            if (hw && have.contains(hwName)) vencName = hwName;
            else if (have.contains(swName)) {
                vencName = swName;
                if (hw) r.notes << tr("No usable NVIDIA encoder found; using the CPU encoder %1.").arg(swName);
            } else if (have.contains(hwName)) vencName = hwName;
            else {
                vencName = hevc ? "libsvtav1" : "libopenh264";
                r.notes << tr("Neither %1 nor %2 is available; using %3.").arg(hwName, swName, vencName);
            }
            QJsonObject g{{"g", s.platform == "twitch-archive" ? 120 : 120}, {"bf", 3}};
            QJsonObject o;
            const bool nv = vencName.endsWith("_nvenc");
            if (nv) {
                o["preset"] = nvPreset(s.speedVsSize);
                if (s.platform == "twitch-archive") {
                    o["rc"] = "cbr";
                    g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M";
                } else {
                    o["rc"] = "vbr";
                    o["cq"] = QString::number(cq);
                    o["spatial-aq"] = "1";
                    o["temporal-aq"] = "1";
                }
                if (hevc) o["profile"] = "main10"; else o["profile"] = "high";
            } else if (vencName == "libx264" || vencName == "libx265") {
                o["preset"] = swPreset(s.speedVsSize);
                if (s.platform == "twitch-archive") { g["bitrate"] = "6M"; g["maxrate"] = "6M"; g["bufsize"] = "12M"; }
                else o["crf"] = QString::number(cq + (vencName == "libx265" ? 2 : 0));
            } else if (vencName == "libsvtav1") {
                o["preset"] = QString::number(std::clamp(12 - int(std::lround(s.speedVsSize * 0.08)), 2, 12));
                o["crf"] = QString::number(cq + 10);
            }
            if (s.platform == "youtube") { g["maxrate"] = "60M"; g["bufsize"] = "120M"; }
            if (s.platform == "discord") {
                int kbps = 600 + s.quality * 14;  // 0.6 .. 2 Mb/s
                o.remove("cq"); o.remove("crf");
                g["bitrate"] = QString::number(kbps) + "k";
                g["maxrate"] = QString::number(int(kbps * 1.1)) + "k";
                g["bufsize"] = QString::number(kbps * 2) + "k";
            }
            const bool tenBit = hevc && vencName != "libopenh264";
            venc = {{"encoder", vencName}, {"media", "video"}, {"pixelFormat", tenBit ? (nv ? "p010le" : "yuv420p10le") : "yuv420p"},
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
        nodes.append(node("vin", "input.video", tr("Video"), 0, 0, vin));
        QString prev = "vin";
        x = 240;
        auto addFilter = [&](const QString& id, const QJsonObject& data) {
            nodes.append(node(id, "filter", data["filter"].toString(), x, 0, data));
            links.append(link(prev, id, "in"));
            prev = id;
            x += 240;
        };
        if (s.platform == "discord")
            addFilter("vscale", {{"filter", "scale"}, {"media", "video"}, {"options", QJsonObject{{"w", "-2"}, {"h", "720"}, {"flags", "lanczos"}}}});
        if (s.platform == "vertical-shorts") {
            addFilter("vcrop", {{"filter", "crop"}, {"media", "video"}, {"options", QJsonObject{{"w", "min(iw\\,ih*9/16)"}, {"h", "ih"}}}});
            addFilter("vscale", {{"filter", "scale"}, {"media", "video"}, {"options", QJsonObject{{"w", "1080"}, {"h", "1920"}, {"flags", "lanczos"}}}});
        }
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
        QString br = s.platform == "discord" ? "96k" : s.platform == "twitch-archive" ? "160k" : s.platform == "vertical-shorts" ? "256k" : "320k";
        aenc = {{"encoder", "aac"}, {"media", "audio"}, {"sampleRate", 48000}, {"channelLayout", "stereo"}, {"global", QJsonObject{{"bitrate", br}}}};
        container = s.platform == "gameplay-archive" ? "matroska" : "mp4";
    }
    nodes.append(node("ain", "input.audio", tr("Audio"), 0, 180, QJsonObject{{"tracks", "mix"}}));
    nodes.append(node("aenc", "encoder", aenc["encoder"].toString(), 240, 180, aenc));
    links.append(link("ain", "aenc", "in"));

    QJsonObject mux{{"format", container}, {"chapters", "markers"}};
    if (container == "mp4") mux["options"] = QJsonObject{{"movflags", "+faststart"}};
    const double mx = std::max(x, 240.0) + 260;
    nodes.append(node("mux", "muxer", container, mx, 90, mux));
    nodes.append(node("out", "output.file", tr("File"), mx + 240, 90, QJsonObject{{"filename", "{host_path}"}}));
    int pin = 0;
    if (!audioOnly) links.append(link("venc", "mux", "in" + QString::number(pin++)));
    links.append(link("aenc", "mux", "in" + QString::number(pin++)));
    links.append(link("mux", "out", "in"));

    r.scene = {{"nodes", nodes}, {"links", links}, {"quick", s.toJson(false)}};
    return r;
}

}  // namespace studio
