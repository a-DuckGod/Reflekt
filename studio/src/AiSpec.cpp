#include "AiSpec.h"

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace studio {

namespace {

const QStringList kPlatforms{"youtube", "twitch-archive", "discord", "vertical-shorts", "gameplay-archive", "master-intermediate", "audio-master"};

// Lower case with the Turkish letters folded to ASCII, so one keyword list covers
// "küçük" and "kucuk" (people often type without the Turkish keyboard).
QString fold(const QString& in) {
    static const QHash<QChar, QChar> map{{QChar(0x0131), 'i'}, {QChar(0x015F), 's'}, {QChar(0x011F), 'g'}, {QChar(0x00FC), 'u'},
                                         {QChar(0x00F6), 'o'}, {QChar(0x00E7), 'c'}, {QChar(0x00E2), 'a'}, {QChar(0x00EE), 'i'},
                                         {QChar(0x00FB), 'u'}, {QChar(0x2019), '\''}};
    const QString lower = in.toLower();
    QString out;
    out.reserve(lower.size());
    for (QChar c : lower) {
        if (c == QChar(0x0307)) continue;  // "İ".toLower() is "i" + combining dot
        out += map.value(c, c);
    }
    return out;
}

// Whole words or phrases; a trailing '*' matches any ending ("yayin*" also finds "yayini").
bool has(const QString& text, const QStringList& patterns) {
    for (QString p : patterns) {
        const bool prefix = p.endsWith('*');
        if (prefix) p.chop(1);
        QString rx = QRegularExpression::escape(p);
        rx.replace("\\ ", "\\s+");
        rx = "(?<![\\p{L}\\p{N}])" + rx + (prefix ? QString() : QStringLiteral("(?![\\p{L}\\p{N}])"));
        if (QRegularExpression(rx, QRegularExpression::UseUnicodePropertiesOption).match(text).hasMatch()) return true;
    }
    return false;
}

bool matches(const QString& text, const char* rx) {
    return QRegularExpression(QString::fromLatin1(rx), QRegularExpression::UseUnicodePropertiesOption).match(text).hasMatch();
}

int toInt(const QJsonValue& v, int def, int lo, int hi) {
    double d = def;
    if (v.isDouble()) d = v.toDouble();
    else if (v.isString()) {
        bool ok = false;
        const double p = v.toString().trimmed().remove('%').toDouble(&ok);
        if (ok) d = p;
    }
    if (!std::isfinite(d)) d = def;
    return std::clamp(int(std::lround(d)), lo, hi);
}

bool toBool(const QJsonValue& v, bool def) {
    if (v.isBool()) return v.toBool();
    if (v.isDouble()) return v.toDouble() != 0;
    if (v.isString()) {
        const QString s = v.toString().trimmed().toLower();
        if (s == "true" || s == "yes" || s == "1") return true;
        if (s == "false" || s == "no" || s == "0") return false;
    }
    return def;
}

QString pick(const QJsonValue& v, const QStringList& allowed, const QString& def, const QHash<QString, QString>& synonyms = {}) {
    QString s = v.toString().trimmed().toLower();
    s.replace('_', '-');
    if (allowed.contains(s)) return s;
    if (synonyms.contains(s)) return synonyms.value(s);
    return def;
}

// "your NVIDIA graphics card (HEVC)": what Quick will encode with, in plain words.
QString encoderPhrase(const QuickSettings& s, const QStringList& fams) {
    if (s.platform == "audio-master") return {};
    if (s.codec == "prores" || (s.platform == "master-intermediate" && s.codec == "auto"))
        return QCoreApplication::translate("AiSpec", "your processor (Apple ProRes)");
    const bool h264 = s.codec == "h264" ? s.hdr == "off"
                    : s.codec == "auto" && (s.platform == "twitch-archive" || s.platform == "discord" || s.platform == "vertical-shorts") && s.hdr == "off";
    const QString codec = s.codec == "av1" ? "AV1" : h264 ? "H.264" : "HEVC";
    if (s.preferHardware && fams.contains("nvenc")) return QCoreApplication::translate("AiSpec", "your NVIDIA graphics card (%1)").arg(codec);
    if (s.preferHardware && fams.contains("amf")) return QCoreApplication::translate("AiSpec", "your AMD graphics card (%1)").arg(codec);
    if (s.preferHardware && fams.contains("qsv")) return QCoreApplication::translate("AiSpec", "your Intel graphics (%1)").arg(codec);
    return QCoreApplication::translate("AiSpec", "your processor (%1)").arg(codec);
}

// "4k", "1080p", 1080, "720" -> one of the allowed heights (0 = platform default).
int pickResolution(const QJsonValue& v) {
    QString s = v.isDouble() ? QString::number(v.toInt()) : v.toString().trimmed().toLower();
    if (s == "4k" || s == "uhd") return 2160;
    if (s == "2k" || s == "qhd") return 1440;
    if (s == "fhd" || s == "full hd") return 1080;
    if (s == "hd") return 720;
    s.remove('p');
    const int h = s.toInt();
    for (int allowed : {2160, 1440, 1080, 720, 480})
        if (h == allowed) return h;
    return 0;
}
int pickFps(const QJsonValue& v) {
    const int f = v.isDouble() ? int(std::lround(v.toDouble())) : v.toString().trimmed().toLower().remove("fps").trimmed().toInt();
    for (int allowed : {24, 25, 30, 50, 60})
        if (f == allowed) return f;
    return 0;
}

}  // namespace

QString cleanText(const QString& s, int maxLen) {
    QString out;
    out.reserve(std::min<qsizetype>(s.size(), maxLen + 1));
    bool space = false;
    for (QChar c : s) {
        const ushort u = c.unicode();
        const bool bidi = (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069) || u == 0x200E || u == 0x200F;
        if (bidi || u == 0xFEFF) continue;
        if (u < 0x20 || (u >= 0x7F && u <= 0x9F) || c.isSpace()) {
            space = !out.isEmpty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        out += c;
        if (out.size() >= maxLen) break;
    }
    if (out.size() > maxLen) out.truncate(maxLen);
    return out.trimmed();
}

QJsonObject extractJsonObject(const QString& text) {
    for (qsizetype start = text.indexOf('{'); start >= 0; start = text.indexOf('{', start + 1)) {
        int depth = 0;
        bool inString = false, escaped = false;
        for (qsizetype i = start; i < text.size(); ++i) {
            const QChar c = text[i];
            if (inString) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') inString = false;
                continue;
            }
            if (c == '"') inString = true;
            else if (c == '{') ++depth;
            else if (c == '}' && --depth == 0) {
                QJsonParseError err;
                const QJsonDocument doc = QJsonDocument::fromJson(text.mid(start, i - start + 1).toUtf8(), &err);
                if (err.error == QJsonParseError::NoError && doc.isObject()) return doc.object();
                break;  // not JSON after all: try the next '{'
            }
        }
    }
    return {};
}

AiReply parseReply(const QString& modelText) {
    AiReply r;
    const QJsonObject o = extractJsonObject(modelText);
    if (o.isEmpty()) return r;
    QString action = o["action"].toString().trimmed().toLower();
    if (action.isEmpty()) action = o.contains("settings") ? "apply" : o.contains("question") ? "ask" : QString();

    if (action == "ask") {
        r.question = cleanText(o["question"].toString(), 200);
        if (r.question.isEmpty()) return r;
        for (const auto& v : o["options"].toArray()) {
            const QString opt = cleanText(v.isString() ? v.toString() : v.isDouble() ? QString::number(v.toDouble()) : QString(), 60);
            if (!opt.isEmpty() && !r.options.contains(opt)) r.options << opt;
            if (r.options.size() == 4) break;
        }
        r.kind = AiReply::Ask;
        return r;
    }
    if (action != "apply") return r;

    // Settings normally sit in "settings"; tolerate them at the top level too.
    const QJsonObject s = o["settings"].isObject() ? o["settings"].toObject() : o;
    static const QHash<QString, QString> platformSynonyms{
        {"twitch", "twitch-archive"}, {"stream", "twitch-archive"}, {"shorts", "vertical-shorts"}, {"tiktok", "vertical-shorts"},
        {"reels", "vertical-shorts"}, {"vertical", "vertical-shorts"}, {"gameplay", "gameplay-archive"}, {"archive", "gameplay-archive"},
        {"master", "master-intermediate"}, {"prores", "master-intermediate"}, {"audio", "audio-master"}, {"audio-only", "audio-master"}};
    QuickSettings q;
    q.platform = pick(s["platform"], kPlatforms, "youtube", platformSynonyms);
    q.quality = toInt(s["quality"], q.quality, 0, 100);
    q.speedVsSize = toInt(s["speedVsSize"], q.speedVsSize, 0, 100);
    q.hdr = pick(s["hdr"], {"off", "pq", "hlg"}, "off", {{"none", "off"}, {"sdr", "off"}, {"hdr10", "pq"}, {"hdr", "pq"}});
    q.preferHardware = toBool(s["preferHardware"], true);
    q.audio = pick(s["audio"], {"auto", "standard", "high", "lossless"}, "auto");
    q.codec = pick(s["codec"], {"auto", "h264", "hevc", "av1", "prores"}, "auto",
                   {{"h.264", "h264"}, {"avc", "h264"}, {"x264", "h264"}, {"h.265", "hevc"}, {"h265", "hevc"}, {"x265", "hevc"}, {"av-1", "av1"}});
    q.resolution = pickResolution(s["resolution"]);
    q.fps = pickFps(s["fps"]);
    q.container = pick(s["container"], {"auto", "mp4", "mkv", "mov"}, "auto", {{"matroska", "mkv"}, {"quicktime", "mov"}});
    q.videoMbps = toInt(s["videoMbps"], 0, 0, 200);
    if (s.contains("targetSizeMB") && !s["targetSizeMB"].isNull()) q.targetSizeMB = toInt(s["targetSizeMB"], -1, 0, 4000);
    q.loudness = pick(s["loudness"], {"off", "youtube", "podcast", "broadcast"}, "off",
                      {{"none", "off"}, {"as-mixed", "off"}, {"-14", "youtube"}, {"streaming", "youtube"}, {"spotify", "youtube"},
                       {"-16", "podcast"}, {"voice", "podcast"}, {"-23", "broadcast"}, {"ebu", "broadcast"}, {"r128", "broadcast"},
                       {"ebu-r128", "broadcast"}, {"tv", "broadcast"}});
    r.settings = q;
    r.name = cleanText(o["name"].toString(), 40);
    if (r.name.isEmpty()) r.name = quickPlatformName(q.platform);
    r.description = cleanText(o["description"].toString(), 200);
    r.explanation = cleanText(o["explanation"].toString(), 600);
    r.kind = AiReply::Apply;
    return r;
}

AiReply offlineRules(const QString& allUserText, const QStringList& fams) {
    const QString t = fold(allUserText);
    QuickSettings q;

    // ---- audio level first: its phrases also say "lossless", which must not count for the picture ----
    static const char* losslessAudioRx =
        "(lossless|kayipsiz|uncompressed)\\W+(\\w+\\W+){0,2}(audio|sound|ses\\w*)|(audio|sound|ses\\w*)\\W+(\\w+\\W+){0,3}(lossless|kayipsiz|uncompressed)";
    static const char* highAudioRx =
        "(high|best|great|good|studio)[\\s-]+(quality\\s+)?(audio|sound)|(audio|sound)\\W+(\\w+\\W+){0,3}(high|best|great)|"
        "(yuksek|iyi|en\\s+iyi)\\s+(kalite(li)?\\s+)?ses\\w*|kaliteli\\s+ses\\w*|ses\\w*\\W+(\\w+\\W+){0,2}(yuksek|iyi)";
    if (matches(t, losslessAudioRx) || has(t, {"flac", "alac"})) q.audio = "lossless";
    else if (matches(t, highAudioRx) || has(t, {"320", "320k", "320 kbps"})) q.audio = "high";
    else if (has(t, {"standard audio", "normal audio", "standart ses*", "normal ses*", "160k", "160 kbps"})) q.audio = "standard";
    QString pic = t;  // the text without the audio phrases, for the picture quality words
    pic.remove(QRegularExpression(QString::fromLatin1(losslessAudioRx)));

    // ---- where it goes ----
    const bool compress = has(t, {"smallest", "smaller", "as small as", "small as possible", "compress*", "sikistir*", "en kucuk", "daha kucuk",
                                  "minimum size", "minimal size", "least space", "save space", "az yer", "yer kaplamasin", "dusuk boyut*"});
    const bool video = has(t, {"video*", "film*", "clip*", "klip*", "movie*", "youtube", "twitch", "discord", "shorts", "tiktok", "reels",
                               "game*", "gameplay", "oyun*", "stream*", "yayin*", "goruntu*"});
    if (has(t, {"audio only", "only audio", "only the audio", "just audio", "just the audio", "audio file", "no video", "without video",
                "podcast*", "sadece ses*", "yalnizca ses*", "yalniz ses*", "sadece muzik*", "ses dosyas*", "videosuz", "goruntusuz"}))
        q.platform = "audio-master";
    else if (has(t, {"prores", "dnxhr", "dnxhd", "intermediate", "master", "mastering", "davinci", "resolve", "after effects",
                     "color grad*", "colour grad*", "renk duzenle*", "ara format*", "ana kopya*"}))
        q.platform = "master-intermediate";
    else if (has(t, {"short", "shorts", "tiktok", "tik tok", "reel", "reels", "instagram", "vertical", "portrait", "9:16", "dikey*"}))
        q.platform = "vertical-shorts";
    else if (has(t, {"discord", "whatsapp", "telegram", "email", "e-mail", "e-posta*", "8 mb", "8mb", "10 mb", "10mb", "25 mb", "25mb", "50 mb", "50mb"}))
        q.platform = "discord";
    else if (has(t, {"twitch", "stream*", "livestream*", "live stream*", "vod", "vods", "kick", "yayin*", "canli yayin*"}))
        q.platform = "twitch-archive";
    else if (has(t, {"youtube", "yt", "you tube", "vimeo"}))
        q.platform = "youtube";
    else if (has(t, {"edit", "editing", "re-edit", "kurgu*", "montaj*"}))
        q.platform = "master-intermediate";
    else if (!compress && has(t, {"small", "small file", "tiny", "kucuk*", "share", "paylas*"}))
        q.platform = "discord";
    else if (has(t, {"archive*", "arsiv*", "gameplay", "game", "games", "gaming", "oyun*", "backup", "yedek*", "keep a copy", "save a copy"}))
        q.platform = "gameplay-archive";
    else if (!video && has(t, {"music", "song*", "album*", "muzik*", "sarki*", "ses", "sesi", "sound"}))
        q.platform = "audio-master";

    // ---- picture quality and file size ----
    if (has(pic, {"best quality", "highest quality", "best possible quality", "max quality", "maximum quality", "lossless", "raw",
                  "without losing quality", "without losing any quality", "no quality loss", "without quality loss", "without any loss",
                  "visually lossless", "as good as", "pristine", "top quality", "kayipsiz", "en iyi", "en yuksek kalite*", "kalite kaybi olmadan",
                  "kalite kaybetmeden", "kaliteyi kaybetmeden", "kalitesini kaybetmeden", "kalite kaybi olmasin", "ham", "orijinal gibi", "original"}))
        q.quality = 92;
    else if (has(pic, {"high quality", "good quality", "great quality", "yuksek kalite*", "iyi kalite*", "kaliteli"}))
        q.quality = 85;
    else if (has(pic, {"low quality", "quality doesn't matter", "quality does not matter", "dusuk kalite*", "kalite onemli degil"}))
        q.quality = 50;
    const bool fast = has(t, {"fast", "faster", "fastest", "quick", "quickly", "asap", "hizli*", "cabuk*", "acele*"});
    if (compress && fast) q.speedVsSize = 50;
    else if (compress) q.speedVsSize = 85;
    else if (fast) q.speedVsSize = 15;

    // ---- HDR and hardware ----
    if (has(t, {"hlg"})) q.hdr = "hlg";
    else if (has(t, {"hdr*", "pq", "dolby vision"}) && !has(t, {"no hdr", "without hdr", "hdr yok", "hdrsiz"})) q.hdr = "pq";
    if (has(t, {"cpu", "no gpu", "without gpu", "without a gpu", "without the gpu", "not the gpu", "don't use the gpu", "dont use the gpu",
                "no graphics card", "without graphics card", "without a graphics card", "software encod*", "processor", "x264", "x265",
                "ekran karti yok*", "ekran kartim yok*", "ekran karti olmadan", "ekran kartsiz", "islemci*", "gpu yok*", "gpu kullanma*", "gpusuz"}))
        q.preferHardware = false;

    // ---- custom choices: format, size, frame rate, file type, bitrate ----
    if (has(t, {"av1", "av-1"})) q.codec = "av1";
    else if (has(t, {"hevc", "h265", "h.265", "x265"})) q.codec = "hevc";
    else if (has(t, {"h264", "h.264", "avc", "x264"})) q.codec = "h264";
    else if (has(t, {"prores"}) && q.platform != "master-intermediate") q.codec = "prores";
    if (has(t, {"4k", "2160p", "2160", "uhd"})) q.resolution = 2160;
    else if (has(t, {"1440p", "1440", "2k", "qhd"})) q.resolution = 1440;
    else if (has(t, {"1080p", "1080", "full hd", "fhd"})) q.resolution = 1080;
    else if (has(t, {"720p", "720"})) q.resolution = 720;
    else if (has(t, {"480p", "480"})) q.resolution = 480;
    {
        static const QRegularExpression fpsRx("\\b(24|25|30|50|60)\\s*(fps|frames|kare)");
        const auto m = fpsRx.match(t);
        if (m.hasMatch()) q.fps = m.captured(1).toInt();
        static const QRegularExpression mbpsRx("\\b(\\d{1,3})\\s*(mbps|mb/s|mbit)");
        const auto b = mbpsRx.match(t);
        if (b.hasMatch()) q.videoMbps = std::clamp(b.captured(1).toInt(), 1, 200);
        // "under 25 MB", "fit in 8mb", "max 50 megabytes", "10 mb'in altinda": a size limit (not "mb/s")
        static const QRegularExpression sizeRx("\\b(\\d{1,4})\\s*(mb|megabytes?|megs?)\\b(?!\\s*/\\s*s)(?!ps)");
        const auto z = sizeRx.match(t);
        if (z.hasMatch()) q.targetSizeMB = std::clamp(z.captured(1).toInt(), 1, 4000);
        else if (has(t, {"nitro"})) q.targetSizeMB = 0;  // Discord Nitro uploads are large: no 10 MB cap
    }
    // ---- loudness ----
    if (has(t, {"normaliz*", "normalis*", "loudness", "lufs", "even out*", "evened out", "same volume", "consistent volume",
                "consistent loudness", "level the audio", "level the sound", "ses seviye*", "ses dengele*", "sesi dengele*",
                "sesi esitle*", "ses esitle*", "normalize*", "normallestir*"})) {
        if (has(t, {"-23", "ebu", "r128", "broadcast", "television", "tv", "televizyon"})) q.loudness = "broadcast";
        else if (has(t, {"-16", "podcast*", "voice", "speech", "spoken", "konusma*", "ses kaydi"})) q.loudness = "podcast";
        else q.loudness = "youtube";
    }
    if (has(t, {"mkv", "matroska"})) q.container = "mkv";
    else if (has(t, {".mov", "mov file", "quicktime"})) q.container = "mov";
    else if (has(t, {"mp4"})) q.container = "mp4";

    AiReply r;
    r.kind = AiReply::Apply;
    r.settings = q;

    // ---- name, description and explanation in plain words ----
    QString trait;
    if (q.platform != "audio-master") {
        if (q.quality >= 90 && q.speedVsSize >= 80) trait = QCoreApplication::translate("AiSpec", "best quality, small file");
        else if (q.quality >= 90) trait = QCoreApplication::translate("AiSpec", "best quality");
        else if (q.speedVsSize >= 80) trait = QCoreApplication::translate("AiSpec", "small file");
        else if (q.speedVsSize <= 20) trait = QCoreApplication::translate("AiSpec", "fast export");
    }
    const QString platformName = quickPlatformName(q.platform);
    r.name = trait.isEmpty() ? platformName : QCoreApplication::translate("AiSpec", "%1 (%2)").arg(platformName, trait);
    if (r.name.size() > 40) r.name = platformName.left(40);
    r.description = QCoreApplication::translate("AiSpec", "Made by the scene assistant from: %1").arg(cleanText(allUserText, 120));

    QStringList says;
    if (q.platform == "youtube") says << QCoreApplication::translate("AiSpec", "This scene is made for YouTube uploads.");
    else if (q.platform == "twitch-archive") says << QCoreApplication::translate("AiSpec", "This scene is made for saving streams.");
    else if (q.platform == "discord") says << QCoreApplication::translate("AiSpec", "This scene keeps files small enough to share in chats like Discord.");
    else if (q.platform == "vertical-shorts") says << QCoreApplication::translate("AiSpec", "This scene makes vertical videos for Shorts, TikTok and Reels.");
    else if (q.platform == "gameplay-archive") says << QCoreApplication::translate("AiSpec", "This scene keeps a high-quality copy of your recordings.");
    else if (q.platform == "master-intermediate") says << QCoreApplication::translate("AiSpec", "This scene makes a large, high-quality master file for further editing.");
    else says << QCoreApplication::translate("AiSpec", "This scene saves only the sound, without any loss.");
    if (q.platform != "audio-master") {
        if (q.quality >= 90 && q.speedVsSize >= 80)
            says << QCoreApplication::translate("AiSpec", "It keeps the picture looking like the original while making the file as small as it can, so exporting takes a bit longer.");
        else if (q.quality >= 90) says << QCoreApplication::translate("AiSpec", "It keeps the picture looking like the original.");
        else if (q.speedVsSize >= 80) says << QCoreApplication::translate("AiSpec", "It makes the file as small as it can, so exporting takes a bit longer.");
        else if (q.speedVsSize <= 20) says << QCoreApplication::translate("AiSpec", "It favours a quick export over the smallest file.");
        else says << QCoreApplication::translate("AiSpec", "It balances picture quality and file size.");
        QString enc = QCoreApplication::translate("AiSpec", "It encodes with %1.").arg(encoderPhrase(q, fams));
        if (q.hdr != "off") enc += ' ' + QCoreApplication::translate("AiSpec", "HDR is kept.");
        says << enc;
    }
    if (q.platform != "audio-master") {
        QStringList custom;
        if (q.resolution > 0) custom << QCoreApplication::translate("AiSpec", "%1p").arg(q.resolution);
        if (q.fps > 0) custom << QCoreApplication::translate("AiSpec", "%1 frames per second").arg(q.fps);
        if (q.targetSizeMB > 0) custom << QCoreApplication::translate("AiSpec", "a file of at most %1 MB").arg(q.targetSizeMB);
        else if (q.videoMbps > 0) custom << QCoreApplication::translate("AiSpec", "about %1 Mb/s").arg(q.videoMbps);
        if (q.container != "auto") custom << QCoreApplication::translate("AiSpec", "an %1 file").arg(q.container.toUpper());
        if (!custom.isEmpty()) says << QCoreApplication::translate("AiSpec", "As you asked: %1.").arg(custom.join(", "));
    }
    if (q.loudness != "off" && q.platform != "master-intermediate")
        says << QCoreApplication::translate("AiSpec", "The sound is evened out to %1 LUFS.")
                    .arg(q.loudness == "youtube" ? QStringLiteral("−14") : q.loudness == "podcast" ? QStringLiteral("−16") : QStringLiteral("−23"));
    if (q.platform != "audio-master" && q.platform != "master-intermediate") {
        if (q.audio == "lossless") says << QCoreApplication::translate("AiSpec", "The sound is saved without loss, which makes the file bigger.");
        else if (q.audio == "high") says << QCoreApplication::translate("AiSpec", "The sound uses high-quality AAC (320 kb/s).");
    }
    r.explanation = says.join(' ');
    return r;
}

QStringList hardwareFamilies(const QSet<QString>& usable) {
    QStringList out;
    for (const char* fam : {"nvenc", "amf", "qsv"})
        if (usable.contains(QString("hevc_") + fam) || usable.contains(QString("h264_") + fam)) out << fam;
    return out;
}

QString describeHardware(const QVariantList& gpus, const QSet<QString>& usable) {
    QStringList cards;
    for (const auto& g : gpus) {
        const QVariantMap m = g.toMap();
        const QString name = cleanText(m["name"].toString(), 80), vendor = cleanText(m["vendor"].toString(), 20);
        if (!name.isEmpty()) cards << (vendor.isEmpty() ? name : QString("%1 (%2)").arg(name, vendor));
        if (cards.size() == 4) break;
    }
    QStringList encoders;
    const QHash<QString, QString> vendorOf{{"nvenc", "NVIDIA NVENC"}, {"amf", "AMD AMF"}, {"qsv", "Intel Quick Sync"}};
    for (const QString& fam : hardwareFamilies(usable)) {
        QStringList codecs;
        if (usable.contains("hevc_" + fam)) codecs << "HEVC";
        if (usable.contains("h264_" + fam)) codecs << "H.264";
        if (usable.contains("av1_" + fam)) codecs << "AV1";
        encoders << QString("%1 (%2)").arg(vendorOf.value(fam), codecs.join(", "));
    }
    QString out = cards.isEmpty() ? QStringLiteral("Graphics: unknown.") : "Graphics: " + cards.join("; ") + ".";
    out += encoders.isEmpty() ? QStringLiteral(" No graphics card video encoder works here, so the processor (CPU) will encode.")
                              : " Hardware video encoders that work: " + encoders.join("; ") + ".";
    return out;
}

QString buildSystemPrompt(const QString& hardwareText) {
    // English instructions; the model answers in the user's language. Kept short: the whole
    // request (with the conversation) has to stay well under 10k characters.
    return QString::fromUtf8(
R"P(You are the scene assistant inside Reflekt Studio, an app that exports videos from Adobe Premiere Pro with FFmpeg. The user describes in plain words what they want; you choose the export settings for them. Most users are not video experts: no jargon in questions or explanations without a short plain explanation.

Reply with exactly ONE JSON object and nothing else (no markdown, no code fences). It is one of:
{"action":"ask","question":"<one short plain-language question>","options":["<2-4 short answers>"]}
{"action":"apply","settings":{"platform":"<id>","quality":<0-100>,"speedVsSize":<0-100>,"hdr":"off|pq|hlg","preferHardware":true|false,"audio":"auto|standard|high|lossless","codec":"auto|h264|hevc|av1|prores","resolution":0|2160|1440|1080|720|480,"fps":0|24|25|30|50|60,"container":"auto|mp4|mkv|mov","videoMbps":<0-200>,"targetSizeMB":<0-4000 or null>,"loudness":"off|youtube|podcast|broadcast"},"name":"<short preset name, at most 40 characters>","description":"<one sentence>","explanation":"<2-3 friendly sentences>"}

You are designing a NEW custom export preset that is saved in the user's library: platform is only the starting point, and the other settings shape it to exactly what the user described.

Settings:
- platform, where the video goes:
  youtube = YouTube uploads: HEVC video, high-quality AAC audio, MP4.
  twitch-archive = saving streams and VODs: H.264 at a steady 6 Mb/s, MP4.
  discord = small files to share in chats (Discord, WhatsApp, email): 720p H.264 that fits in 10 MB (Discord's free upload limit) unless targetSizeMB says otherwise.
  vertical-shorts = Shorts / TikTok / Reels: cropped to vertical 9:16, 1080x1920, H.264.
  gameplay-archive = keeping a high-quality copy of gameplay or recordings: HEVC at extra quality, MKV.
  master-intermediate = a master file for further editing or color grading: Apple ProRes with uncompressed audio, MOV, very large.
  audio-master = sound only, lossless FLAC.
- quality, picture quality: 90-100 = visually lossless (looks like the original), 70 = high, 40 = balanced, below 30 = low.
- speedVsSize: 0 = fastest export, bigger file ... 100 = smallest file, slower export. 30 is a good default; 80-90 when the user wants the smallest file.
- hdr: off unless the user mentions HDR; pq = HDR10, hlg = HLG.
- preferHardware: true = use the graphics card's video encoder when there is one (much faster, recommended); false = processor only. The app picks the concrete encoder from the hardware below; never name encoders the hardware doesn't have.
- audio: auto = the platform's usual audio (recommended); standard = AAC 160 kb/s; high = AAC 320 kb/s; lossless = ALAC/FLAC, much larger. master-intermediate and audio-master are always lossless.
- codec: auto = the platform's usual format. h264 = plays everywhere; hevc = same quality in about half the size; av1 = smallest files, but choose it only when the user asks for AV1 or the hardware list above shows an AV1 encoder (otherwise it is slow software encoding); prores = huge editing files.
- resolution: output height (the short side for vertical); 0 = keep the platform's default. Only set it when the user asks for a size (4K = 2160, 1440p, 1080p, 720p, 480p) or it clearly helps (e.g. 720p for a tiny file).
- fps: 0 = as the sequence; set 24/25/30/50/60 only when asked.
- container: auto unless the user names a file type (mkv survives interrupted exports; mov for Apple/editing).
- videoMbps: 0 = constant quality from "quality" (recommended); set a bitrate only when the user asks for one or a size limit per minute.
- targetSizeMB: the most the whole file may weigh, in MB, whatever its length (the app lowers the bitrate for longer videos). null = the platform's default (discord: 10 MB, Discord's free upload limit; others: no limit); 0 = no limit. Set it when the user names a size ("under 25 MB", "fits an email") or a service with an upload limit; 0 for Discord Nitro.
- loudness: off = keep the mix as it is (recommended unless asked); youtube = even out to -14 LUFS (YouTube, Spotify, most streaming); podcast = -16 LUFS (podcasts, voice); broadcast = -23 LUFS (EBU R128, TV). Set it only when the user asks for even, normalized or consistent volume, or names a loudness target. Ignored by master-intermediate.

Hardware on this PC: )P") + hardwareText + QString::fromUtf8(R"P(

Rules:
- Apply directly whenever the description is clear enough, with sensible defaults for anything not mentioned.
- The name describes this preset (e.g. "Tiny 720p clips for chat", "4K60 YouTube, smallest file"), not just the platform.
- Ask only when the answer really changes the result (for example where the video will be published when that isn't stated, or the audio quality when it matters and is unclear). At most 2 questions in the whole conversation, one per reply, each with 2-4 short options.
- "As good as the original/raw", "lossless" or "no quality loss" for the picture means quality 90-95, not a lossless codec. "Smallest file" means speedVsSize 80-90.
- The explanation says in plain words what was chosen and why, and names the encoder in plain words, e.g. "your NVIDIA graphics card (HEVC)" or "your processor (H.264)".
- Never show the setting names or their numbers (quality, speedVsSize, preferHardware, 93, 85...) in the name, description or explanation; describe them in words such as "very high quality" or "the smallest file".
- Write question, options, name, description and explanation in the language the user writes in.)P");
}

QVariantMap replyToMap(const AiReply& r) {
    const QuickSettings& s = r.settings;
    return {{"settings", QVariantMap{{"platform", s.platform}, {"quality", s.quality}, {"speedVsSize", s.speedVsSize}, {"hdr", s.hdr},
                                     {"preferHardware", s.preferHardware}, {"audio", s.audio}, {"codec", s.codec},
                                     {"resolution", s.resolution}, {"fps", s.fps}, {"container", s.container}, {"videoMbps", s.videoMbps},
                                     {"targetSizeMB", s.targetSizeMB >= 0 ? QVariant(s.targetSizeMB) : QVariant()},
                                     {"loudness", s.loudness}}},
            {"name", r.name}, {"description", r.description}, {"explanation", r.explanation}};
}

}  // namespace studio
