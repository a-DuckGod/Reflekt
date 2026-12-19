#include "Naming.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace transcode {

bool isMediaFile(const QString& path) {
    static const QSet<QString> exts = {
        "mp4", "m4v", "mov", "mkv", "webm", "avi", "mxf", "ts", "m2ts", "mts", "mpg", "mpeg", "vob", "wmv", "flv", "3gp",
        "mp3", "wav", "flac", "aac", "m4a", "ogg", "opus", "wma", "aif", "aiff", "ac3", "eac3", "dts", "caf",
        "gif", "y4m", "dv", "nut", "ivf", "hevc", "h264", "264", "265", "prores"};
    if (!exts.contains(QFileInfo(path).suffix().toLower())) return false;
    // Exports retain their real extension in a private folder until publication.
    // Never re-import a working file, including one left behind by a crashed host.
    static const QRegularExpression stage(R"((?:^|/)\.reflekt-[0-9a-f]{8}-[0-9a-f]{8}\.partial/)",
                                          QRegularExpression::CaseInsensitiveOption);
    return !stage.match(QDir::fromNativeSeparators(path)).hasMatch();
}

QString outputPathFor(const QString& source, const QString& sceneName, const QString& ext, const OutputRule& rule,
                      const QDateTime& now, const std::function<bool(const QString&)>& exists) {
    QFileInfo src(source);
    QString dir = rule.mode == "folder" && !rule.folder.isEmpty() ? rule.folder : src.absolutePath();
    QString name = rule.pattern.isEmpty() ? QStringLiteral("{name}") : rule.pattern;
    name.replace("{name}", src.completeBaseName());
    name.replace("{scene}", sceneName);
    name.replace("{date}", now.toString("yyyy-MM-dd"));
    name.replace("{time}", now.toString("HH-mm-ss"));
    name.replace("{ext_in}", src.suffix());
    static const QRegularExpression bad(R"([<>:"/\\|?*\x00-\x1F])");
    name.replace(bad, "_");
    name = name.trimmed();
    while (name.endsWith('.') || name.endsWith(' ')) name.chop(1);  // Windows rejects trailing dots and spaces
    if (name.isEmpty() || name == "." || name == "..") name = src.completeBaseName();

    auto build = [&](const QString& n) { return QDir::cleanPath(dir + "/" + n + "." + ext); };
    QString out = build(name);
    if (QDir::cleanPath(QFileInfo(out).absoluteFilePath()).compare(QDir::cleanPath(src.absoluteFilePath()), Qt::CaseInsensitive) == 0) {
        name += " (Reflekt)";
        out = build(name);
    }
    // One arg() call: chained arg()s would also replace a "%1" or "%2" inside the file name.
    for (int i = 2; exists(out) && i < 10000; ++i) out = build(QString("%1 (%2)").arg(name, QString::number(i)));
    return out;
}

bool StabilityTracker::observe(const QString& path, qint64 size, const QDateTime& modified, qint64 nowMs, bool openable) {
    return observe(path, size, modified, nowMs, [openable] { return openable; });
}

bool StabilityTracker::observe(const QString& path, qint64 size, const QDateTime& modified, qint64 nowMs,
                               const std::function<bool()>& openable) {
    auto it = seen_.find(path);
    if (it == seen_.end() || it->size != size || it->modified != modified) {
        seen_[path] = {size, modified, nowMs, false};
        return false;
    }
    if (it->reported || size <= 0) return false;
    if (nowMs - it->sinceMs < quietMs_) return false;
    if (!openable()) return false;
    it->reported = true;
    return true;
}

}  // namespace transcode
