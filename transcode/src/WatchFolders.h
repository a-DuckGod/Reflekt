// Watch folders: new media files that finish arriving in a watched folder are
// queued with that folder's scene. Each file is handled once (remembered by
// path + size + modification time in <store>/transcode-watch.json, which drops
// files deleted or changed since on each start), and the outputs Reflekt
// writes are never picked up again.
#pragma once

#include "Naming.h"

#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantList>

namespace transcode {

class WatchFolders : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList entries READ entries NOTIFY entriesChanged)

public:
    // Tests can inject a short quiet/poll interval; shipping defaults stay conservative.
    explicit WatchFolders(QObject* parent = nullptr, qint64 quietMs = 3000, int pollMs = 2000);
    QVariantList entries() const;
    QJsonObject entry(const QString& id) const;

    Q_INVOKABLE QString add(const QString& folder);
    Q_INVOKABLE void remove(const QString& id);
    Q_INVOKABLE void setField(const QString& id, const QString& key, const QVariant& value);

    // Outputs and finished sources must not be treated as new arrivals.
    void ignorePath(const QString& path);
    // A queued file ended (done/failed): remember it so it isn't queued again.
    void markHandled(const QString& path);
    void scanNow();

signals:
    void entriesChanged();
    void fileReady(const QString& path, const QString& entryId);

private:
    void load();
    void save();
    void rewatch();
    void scanEntry(const QJsonObject& e);
    QString key(const QString& path) const;  // path|size|mtime
    void loadHandled();
    void saveHandled();

    QList<QJsonObject> entries_;
    QFileSystemWatcher watcher_;
    QTimer timer_;
    QElapsedTimer clock_;
    StabilityTracker tracker_;
    int pollMs_ = 2000;
    QSet<QString> handled_;   // keys
    QSet<QString> ignored_;   // paths
    QSet<QString> queued_;    // paths queued in this session
};

}  // namespace transcode
