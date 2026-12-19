#include "WatchFolders.h"

#include "Core.h"

#include <algorithm>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>

#include <windows.h>

namespace transcode {

namespace {

// Can we read it without sharing writes? Fails while a copy or recording still
// has the file open for writing.
bool openableExclusively(const QString& path) {
    HANDLE h = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

QString norm(const QString& p) { return QDir::cleanPath(QFileInfo(p).absoluteFilePath()).toLower(); }

QString handledFile() { return studio::Core::instance().storeDir() + "/transcode-watch.json"; }

}  // namespace

WatchFolders::WatchFolders(QObject* parent, qint64 quietMs, int pollMs)
    : QObject(parent), tracker_(quietMs), pollMs_(std::max(1, pollMs)) {
    clock_.start();
    load();
    loadHandled();
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { timer_.start(0); });
    // Polling as well: change notifications are unreliable on network shares.
    timer_.setInterval(pollMs_);
    connect(&timer_, &QTimer::timeout, this, [this] {
        timer_.setInterval(pollMs_);
        scanNow();
    });
    timer_.start();
    rewatch();
}

QVariantList WatchFolders::entries() const {
    QVariantList out;
    for (auto& e : entries_) out << e.toVariantMap();
    return out;
}

QJsonObject WatchFolders::entry(const QString& id) const {
    for (auto& e : entries_)
        if (e["id"].toString() == id) return e;
    return {};
}

QString WatchFolders::add(const QString& folder) {
    QJsonObject e{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                  {"folder", QDir::cleanPath(folder)},
                  {"sceneId", ""},
                  {"outputMode", "folder"},
                  {"outputFolder", QDir::cleanPath(folder + "/Reflekt")},
                  {"subfolders", false},
                  {"afterSuccess", "keep"},
                  {"enabled", true}};
    entries_ << e;
    save();
    rewatch();
    emit entriesChanged();
    return e["id"].toString();
}

void WatchFolders::remove(const QString& id) {
    for (int i = 0; i < entries_.size(); ++i)
        if (entries_[i]["id"].toString() == id) {
            entries_.removeAt(i);
            save();
            rewatch();
            emit entriesChanged();
            return;
        }
}

void WatchFolders::setField(const QString& id, const QString& key, const QVariant& value) {
    for (auto& e : entries_)
        if (e["id"].toString() == id) {
            e[key] = QJsonValue::fromVariant(value);
            save();
            rewatch();
            emit entriesChanged();
            return;
        }
}

void WatchFolders::ignorePath(const QString& path) { ignored_.insert(norm(path)); }

void WatchFolders::markHandled(const QString& path) {
    handled_.insert(key(path));
    queued_.remove(norm(path));
    tracker_.forget(norm(path));  // never observed again: its handled key skips it from now on
    saveHandled();
}

QString WatchFolders::key(const QString& path) const {
    QFileInfo fi(path);
    return QString("%1|%2|%3").arg(norm(path)).arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
}

void WatchFolders::scanNow() {
    for (auto& e : entries_)
        if (e["enabled"].toBool()) scanEntry(e);
}

void WatchFolders::scanEntry(const QJsonObject& e) {
    const QString folder = e["folder"].toString();
    if (!QFileInfo(folder).isDir()) return;
    const QString outFolder = e["outputFolder"].toString();
    const QString out = e["outputMode"].toString() == "folder" && !outFolder.isEmpty() ? norm(outFolder) : QString();
    QDirIterator it(folder, QDir::Files | QDir::NoDotAndDotDot,
                    e["subfolders"].toBool() ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        QString p = it.next();
        QString n = norm(p);
        if (!isMediaFile(p) || ignored_.contains(n) || queued_.contains(n)) continue;
        if (!out.isEmpty() && n.startsWith(out + "/")) continue;     // our own output folder
        if (n.contains("/done/") && n.startsWith(norm(folder) + "/done/")) continue;  // finished sources
        if (handled_.contains(key(p))) continue;
        QFileInfo fi(p);
        if (tracker_.observe(n, fi.size(), fi.lastModified(), clock_.elapsed(), [&p] { return openableExclusively(p); })) {
            queued_.insert(n);
            emit fileReady(p, e["id"].toString());
        }
    }
}

void WatchFolders::rewatch() {
    if (!watcher_.directories().isEmpty()) watcher_.removePaths(watcher_.directories());
    for (auto& e : entries_)
        if (e["enabled"].toBool() && QFileInfo(e["folder"].toString()).isDir()) watcher_.addPath(e["folder"].toString());
}

void WatchFolders::load() {
    QJsonArray arr = QJsonDocument::fromJson(QSettings().value("watchFolders").toByteArray()).array();
    for (const auto& v : arr) entries_ << v.toObject();
}

void WatchFolders::save() {
    QJsonArray arr;
    for (auto& e : entries_) arr << e;
    QSettings().setValue("watchFolders", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void WatchFolders::loadHandled() {
    QFile f(handledFile());
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    f.close();
    // Forget files that were deleted or changed since: their keys can never match again, and
    // the list would otherwise grow forever. A key is kept while its folder can't be reached
    // (an offline share or drive), so its files aren't queued again when it comes back.
    for (const auto& v : arr) {
        const QString k = v.toString();
        const int mtimeBar = k.lastIndexOf('|');
        if (mtimeBar <= 0) continue;  // not a key we wrote
        const int sizeBar = k.lastIndexOf('|', mtimeBar - 1);
        if (sizeBar <= 0) continue;  // not a key we wrote
        const QString path = k.left(sizeBar);
        const QFileInfo fi(path);
        if (!fi.dir().exists() || (fi.isFile() && key(path) == k)) handled_.insert(k);
    }
    if (handled_.size() != arr.size()) saveHandled();
}

void WatchFolders::saveHandled() {
    QJsonArray arr;
    for (auto& k : handled_) arr << k;
    QSaveFile f(handledFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

}  // namespace transcode
