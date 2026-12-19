// Reflekt Transcode controller, exposed to QML as `app`.
#pragma once

#include "JobModel.h"
#include "WatchFolders.h"

#include <reflekt/reflekt.h>

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

namespace transcode {

class App : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool coreOk READ coreOk CONSTANT)
    Q_PROPERTY(QString coreError READ coreError CONSTANT)
    Q_PROPERTY(transcode::JobModel* jobs READ jobs CONSTANT)
    Q_PROPERTY(transcode::WatchFolders* watch READ watch CONSTANT)
    Q_PROPERTY(QVariantList scenes READ scenes NOTIFY scenesChanged)
    Q_PROPERTY(QString defaultScene READ defaultScene WRITE setDefaultScene NOTIFY settingsChanged)
    Q_PROPERTY(QString outputMode READ outputMode WRITE setOutputMode NOTIFY settingsChanged)       // source | folder
    Q_PROPERTY(QString outputFolder READ outputFolder WRITE setOutputFolder NOTIFY settingsChanged)
    Q_PROPERTY(QString namePattern READ namePattern WRITE setNamePattern NOTIFY settingsChanged)
    Q_PROPERTY(int parallel READ parallel WRITE setParallel NOTIFY settingsChanged)
    Q_PROPERTY(QString gpuDecode READ gpuDecode WRITE setGpuDecode NOTIFY settingsChanged)  // never | hevc | always
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged)             // the queue is processing
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY settingsChanged)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY settingsChanged)
    Q_PROPERTY(bool micaActive READ micaActive WRITE setMicaActive NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap ffmpeg READ ffmpeg CONSTANT)
    Q_PROPERTY(QString toast READ toast NOTIFY toastChanged)
    Q_PROPERTY(QString page READ page WRITE setPage NOTIFY pageChanged)  // queue | watch | settings

public:
    explicit App(QObject* parent = nullptr);
    ~App() override;

    bool coreOk() const;
    QString coreError() const;
    JobModel* jobs() { return &jobs_; }
    WatchFolders* watch() { return &watch_; }
    QVariantList scenes() const { return scenes_; }
    QString defaultScene() const;
    void setDefaultScene(const QString& id);
    QString outputMode() const;
    void setOutputMode(const QString& m);
    QString outputFolder() const;
    void setOutputFolder(const QString& f);
    QString namePattern() const;
    void setNamePattern(const QString& p);
    int parallel() const;
    QString gpuDecode() const;
    void setGpuDecode(const QString& mode);
    void setParallel(int n);
    bool running() const { return running_; }
    void setRunning(bool r);
    QString theme() const;
    void setTheme(const QString& t);
    QString language() const;
    void setLanguage(const QString& l);
    bool micaActive() const { return mica_; }
    void setMicaActive(bool m);
    QVariantMap ffmpeg() const;
    QString toast() const { return toast_; }
    QString page() const { return page_; }
    void setPage(const QString& p);

    Q_INVOKABLE void addUrls(const QList<QUrl>& urls);  // files and folders (folders: their media files)
    Q_INVOKABLE void addPaths(const QStringList& paths, const QString& sceneId = {}, const QString& origin = {});
    Q_INVOKABLE void setJobScene(int id, const QString& sceneId);
    Q_INVOKABLE void cancelJob(int id);
    Q_INVOKABLE void retryJob(int id);
    Q_INVOKABLE void removeJob(int id);
    Q_INVOKABLE void clearFinished();
    Q_INVOKABLE void cancelAll();
    Q_INVOKABLE void revealOutput(int id);
    Q_INVOKABLE void openLogFolder();
    Q_INVOKABLE void openInStudio(const QString& sceneId);
    Q_INVOKABLE void copyText(const QString& text);
    Q_INVOKABLE QString sceneName(const QString& id) const;
    Q_INVOKABLE QString outputPreview(const QString& sceneId) const;  // example output name for the settings row
    Q_INVOKABLE QString urlToLocalPath(const QUrl& url) const;
    Q_INVOKABLE void showToast(const QString& text);

signals:
    void scenesChanged();
    void settingsChanged();
    void runningChanged();
    void toastChanged();
    void pageChanged();
    void languageChangeRequested(const QString& lang);

private:
    void rescanScenes();
    void tick();
    bool startJob(Job& j);
    void finishJob(Job& j, rk_transcode* t);
    void probe(int id, const QString& path);
    QJsonObject watchEntryFor(const Job& j) const;

    JobModel jobs_;
    WatchFolders watch_;
    QVariantList scenes_;
    QHash<int, rk_transcode*> active_;
    QTimer tickTimer_, toastTimer_, rescanTimer_;
    QFileSystemWatcher storeWatcher_;
    bool running_ = false;
    bool mica_ = false;
    QString toast_;
    QString page_ = "queue";
};

}  // namespace transcode
