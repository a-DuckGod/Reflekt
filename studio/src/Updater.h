// Reflekt's updater, shared by Studio and Transcode (QML: `updater`).
// Checks a signed manifest (see UpdateCheck.h), downloads the installer, checks
// its SHA-256 and runs it silently; the app then quits so files can be replaced.
#pragma once

#include "UpdateCheck.h"

#include <QFuture>
#include <QObject>
#include <QTimer>

#include <QList>
#include <QPair>

#include <atomic>
#include <functional>
#include <mutex>

namespace studio {

class Updater : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool configured READ configured CONSTANT)  // this build has an update URL and key
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString state READ state NOTIFY changed)  // idle checking upToDate available downloading error
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY changed)
    Q_PROPERTY(QString lastChecked READ lastChecked NOTIFY changed)

public:
    // restartApp: "studio" or "transcode" (passed to the installer to reopen the app afterwards).
    // url/publicKey default to the build's REFLEKT_UPDATE_URL / REFLEKT_UPDATE_PUBKEY.
    explicit Updater(const QString& restartApp, QObject* parent = nullptr, const QString& url = {}, const QString& publicKey = {});
    ~Updater() override;

    bool configured() const { return !url_.isEmpty() && !key_.isEmpty(); }
    QString currentVersion() const;
    QString state() const { return state_; }
    QString latestVersion() const { return manifest_.version; }
    QString notes() const { return manifest_.notes; }
    double progress() const { return progress_; }
    QString error() const { return error_; }
    bool autoCheck() const;
    void setAutoCheck(bool on);
    QString lastChecked() const;

    Q_INVOKABLE void checkNow();
    // Downloads, verifies and starts the installer. Fails (state "error") while Premiere/AME run.
    Q_INVOKABLE void install();

    // Test hooks: whether an Adobe host blocks installing; called instead of starting the installer.
    std::function<bool()> hostRunning;
    std::function<void(const QString& setupPath)> launchHook;
    QString downloadedPath() const { return downloaded_; }

signals:
    void changed();
    void quitRequested();  // the installer is running; the app should close now

private:
    void setState(const QString& s, const QString& err = {});

    QString restartApp_, url_, key_, version_;
    QString state_ = "idle", error_, downloaded_;
    UpdateManifest manifest_;
    double progress_ = 0;
    QTimer timer_;
    QFuture<void> work_;
    std::atomic<bool> cancel_{false};
};

// HTTP(S) GET through WinHTTP (system TLS and proxy settings). If sinkPath is set the
// body is streamed to that file and the returned array is empty.
QByteArray httpGet(const QUrl& url, QString* err, const QString& sinkPath = {},
                   const std::function<bool(qint64 got, qint64 total)>& progress = {});

// Lets another thread stop an httpPost that is waiting on the network (WinHTTP ends a
// blocking call when its request handle is closed).
class HttpAbort {
public:
    void abort();
    bool aborted() const { return aborted_.load(); }
    // Used by httpPost: the request handle is closed by whichever side lets go of it.
    bool attach(void* request);  // false when already aborted
    void* detach();              // the handle, or nullptr when abort() closed it

private:
    std::mutex m_;
    void* request_ = nullptr;
    std::atomic<bool> aborted_{false};
};

// HTTP(S) POST through WinHTTP, User-Agent "ReflektStudio". Returns the body for any HTTP
// status (so an error message from the server can be read); *status is 0 and *err set when
// no answer arrived (network, timeout, abort). Each wait is bounded by timeoutMs; bodies over
// 1 MB are refused. Only HTTPS, or plain HTTP to this machine (tests).
QByteArray httpPost(const QUrl& url, const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers, int timeoutMs,
                    int* status, QString* err, HttpAbort* abort = nullptr);

// True while Premiere Pro, Media Encoder or PProHeadless runs (they lock the exporter).
bool adobeHostRunning();

}  // namespace studio
