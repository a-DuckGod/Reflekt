// Pure helpers for Reflekt Transcode (unit-tested): which files count as media,
// where an output goes, and when a file in a watch folder has finished arriving.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>

#include <functional>

namespace transcode {

// File extensions offered to the decoder (lower case, no dot).
bool isMediaFile(const QString& path);

struct OutputRule {
    QString mode = "source";      // "source" = next to the source file, "folder" = into `folder`
    QString folder;
    QString pattern = "{name}";   // {name} {scene} {date} {time} {ext_in}
};

// <dir>/<pattern>.<ext>, never the source itself and never an existing file:
// " (Reflekt)" is added when it would overwrite the source, " (2)", " (3)"... when taken.
QString outputPathFor(const QString& source, const QString& sceneName, const QString& ext, const OutputRule& rule,
                      const QDateTime& now, const std::function<bool(const QString&)>& exists);

// A file is ready when its size and modification time haven't changed for
// `quietMs` and it can be opened for reading without sharing writes
// (a copy or recording in progress keeps it open for writing).
class StabilityTracker {
public:
    explicit StabilityTracker(qint64 quietMs = 3000) : quietMs_(quietMs) {}
    // Returns true once when the file has settled.
    bool observe(const QString& path, qint64 size, const QDateTime& modified, qint64 nowMs, bool openable);
    // The same, but asks `openable` only once size and time have been quiet long enough, so
    // a file that is still growing isn't opened on every scan.
    bool observe(const QString& path, qint64 size, const QDateTime& modified, qint64 nowMs, const std::function<bool()>& openable);
    void forget(const QString& path) { seen_.remove(path); }

private:
    struct Seen { qint64 size; QDateTime modified; qint64 sinceMs; bool reported; };
    QHash<QString, Seen> seen_;
    qint64 quietMs_;
};

}  // namespace transcode
