#include "Estimate.h"

#include <QJsonArray>
#include <cmath>

namespace studio {

namespace {

// "12M", "320k", "1.5M", "800000" -> bits per second.
double parseRate(const QString& s) {
    if (s.isEmpty()) return 0;
    QString t = s.trimmed();
    double mul = 1;
    if (t.endsWith('M', Qt::CaseInsensitive)) { mul = 1e6; t.chop(1); }
    else if (t.endsWith('k', Qt::CaseInsensitive)) { mul = 1e3; t.chop(1); }
    else if (t.endsWith('G', Qt::CaseInsensitive)) { mul = 1e9; t.chop(1); }
    bool ok = false;
    double v = t.toDouble(&ok);
    return ok ? v * mul : 0;
}

QJsonObject findNode(const QJsonArray& nodes, const QString& id) {
    for (const auto& n : nodes)
        if (n.toObject()["id"].toString() == id) return n.toObject();
    return {};
}

}  // namespace

SizeEstimate estimateSize(const QJsonObject& scene, int width, int height, double fps) {
    SizeEstimate e;
    const QJsonArray nodes = scene["nodes"].toArray();
    const QJsonArray links = scene["links"].toArray();

    // Output resolution and frame rate: honour scale filters with explicit sizes and fps filters
    // upstream of the encoder.
    auto outSize = [&](const QString& encId, int& w, int& h, double& f) {
        w = width;
        h = height;
        f = fps;
        QString cur = encId;
        for (int guard = 0; guard < 32; ++guard) {
            QString src;
            for (const auto& l : links)
                if (l.toObject()["to"].toObject()["node"].toString() == cur) src = l.toObject()["from"].toObject()["node"].toString();
            if (src.isEmpty()) break;
            QJsonObject n = findNode(nodes, src);
            if (n["type"] != "filter") break;
            QJsonObject d = n["data"].toObject();
            if (d["filter"] == "scale") {
                QJsonObject o = d["options"].toObject();
                int sw = o["w"].toString().toInt(), sh = o["h"].toString().toInt();
                if (sh > 0 && sw > 0) { w = sw; h = sh; }
                else if (sh > 0 && height > 0) { w = int(std::lround(double(width) * sh / height / 2)) * 2; h = sh; }
            }
            if (d["filter"] == "fps") {
                const double v = d["options"].toObject()["fps"].toString().toDouble();
                if (v > 0) f = v;
            }
            cur = src;
        }
    };

    double lowV = 0, highV = 0, bestV = 0, audioBps = 0;
    QString basis;
    for (const auto& v : nodes) {
        QJsonObject n = v.toObject();
        if (n["type"] != "encoder" || !n.value("enabled").toBool(true)) continue;
        QJsonObject d = n["data"].toObject();
        QJsonObject g = d["global"].toObject(), o = d["options"].toObject();
        QString enc = d["encoder"].toString();
        if (d["media"] == "audio") {
            double br = parseRate(g["bitrate"].toString());
            const QString layout = d["channelLayout"].toString();
            int ch = layout.startsWith("7.1") ? 8 : layout.startsWith("5.1") ? 6 : layout == "mono" ? 1 : 2;
            int rate = d["sampleRate"].toInt(48000);
            if (enc.startsWith("pcm_")) br = rate * ch * (enc.contains("24") ? 24 : enc.contains("32") ? 32 : 16);
            // Lossless packs real-world 24-bit audio to about half: ~1.1 Mb/s for 48 kHz stereo.
            else if (enc == "flac" || enc == "alac") br = rate * ch * (d["sampleFormat"].toString().contains("16") ? 16 : 24) * 0.5;
            else if (br <= 0) br = enc == "aac" ? 128000.0 * ch / 2 : 160000;
            audioBps += br;
            continue;
        }
        int w, h;
        double f;
        outSize(n["id"].toString(), w, h, f);
        const double pixRate = double(w) * h * f;
        const double ref = 1920.0 * 1080 * 60;
        double bitrate = parseRate(g["bitrate"].toString());
        double maxrate = parseRate(g["maxrate"].toString());
        double best = 0, lo = 0, hi = 0;
        if (const double target = g["targetSizeMB"].toDouble(); target > 0) {
            // The bitrate follows the export's length, so only the limit is certain.
            e.targetSizeMB = e.targetSizeMB > 0 ? std::min(e.targetSizeMB, target) : target;
            basis = QString("%1×%2 at %3 fps, at most %4 MB").arg(w).arg(h).arg(f).arg(target);
            continue;
        }
        if (enc == "prores_ks" || enc == "prores" || enc == "prores_aw") {
            static const double mbps1080p60[] = {90, 204, 294, 440, 660, 1000};  // proxy, LT, 422, HQ, 4444, 4444XQ
            int p = std::clamp(o["profile"].toString("2").toInt(), 0, 5);
            best = lo = hi = mbps1080p60[p] * 1e6 * pixRate / ref;
            basis = QString("ProRes profile %1").arg(p);
        } else if (enc == "dnxhd") {
            best = lo = hi = 440e6 * pixRate / ref;
            basis = "DNxHR";
        } else if (enc == "ffv1" || enc == "utvideo") {
            best = 600e6 * pixRate / ref;
            lo = best * 0.6;
            hi = best * 1.5;
            basis = "lossless";
        } else if (bitrate > 0 && !o.contains("cq") && !o.contains("crf") && !o.contains("global_quality") && !o.contains("qp_p")) {
            best = lo = hi = bitrate;
            basis = QString("%1 Mb/s").arg(bitrate / 1e6, 0, 'f', 1);
        } else {
            // Constant quality: ~0.10 bits/pixel at CQ/CRF 19 for HEVC-class codecs,
            // doubling every 6 steps; H.264 needs ~1.4x. Real content varies 3x either way.
            // The quality value by encoder family: NVENC cq, x264/x265 crf, QSV global_quality
            // (ICQ) and AMF qp_p (constant QP) share roughly one scale.
            const char* qKey = o.contains("cq") ? "cq" : o.contains("crf") ? "crf" : o.contains("global_quality") ? "global_quality" : o.contains("qp_p") ? "qp_p" : "crf";
            double q = o[qKey].toString("23").toDouble();
            double bpp = 0.10 * std::pow(2.0, (19.0 - q) / 6.0);
            if (enc.startsWith("h264") || enc == "libx264") bpp *= 1.4;
            if (enc.contains("av1")) bpp *= 0.75;
            best = bpp * pixRate;
            lo = best / 2.5;
            hi = best * 2.5;
            if (maxrate > 0) { best = std::min(best, maxrate); hi = std::min(hi, maxrate); lo = std::min(lo, maxrate); }
            basis = QString("%1 %2").arg(o.contains("cq") ? "CQ" : o.contains("global_quality") ? "ICQ" : o.contains("qp_p") ? "QP" : "CRF").arg(q);
        }
        bestV += best;
        lowV += lo;
        highV += hi;
        basis = QString("%1×%2 at %3 fps, %4").arg(w).arg(h).arg(f).arg(basis);
    }
    if (bestV <= 0 && audioBps <= 0 && e.targetSizeMB <= 0) return e;
    auto mbPerMin = [](double bps) { return bps * 60 / 8 / 1e6; };
    e.valid = true;
    e.videoMbps = bestV / 1e6;
    e.audioKbps = audioBps / 1e3;
    e.mbPerMinute = mbPerMin(bestV + audioBps);
    e.lowMbPerMinute = mbPerMin(lowV + audioBps);
    e.highMbPerMinute = mbPerMin(highV + audioBps);
    e.basis = basis.isEmpty() ? QStringLiteral("audio only") : basis;
    return e;
}

}  // namespace studio
