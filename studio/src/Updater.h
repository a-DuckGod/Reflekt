// Reflekt's updater, shared by Studio and Transcode (QML: `updater`).
// Checks a signed manifest (see UpdateCheck.h) shortly after start and then hourly, downloads the
// installer and checks its SHA-256. The installer runs only after the app has closed (finish()):
//   - when the user asked for it (install(): the app closes, updates and reopens), or
//   - with "Install updates automatically", when the user closes the app and nothing else of
//     Reflekt's, nor Premiere or Media Encoder, is running. Installed copies only: a build folder
//     never installs on its own.
#pragma once

#include "UpdateCheck.h"

#include <QDateTime>
#include <QFuture>
#include <QObject>
#include <QStringList>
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
    // idle checking upToDate available downloading ready error
    // (ready: downloaded and verified; installs when the app closes, or now through install())
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY changed)
    Q_PROPERTY(bool autoInstall READ autoInstall WRITE setAutoInstall NOTIFY changed)
    Q_PROPERTY(bool installedCopy READ installedCopy NOTIFY changed)        // installed by setup.exe, not a build folder
    Q_PROPERTY(bool installRequested READ installRequested NOTIFY changed)  // install() was called: closing once downloaded
    Q_PROPERTY(bool installsOnClose READ autoInstallActive NOTIFY changed)  // a ready update installs when the app closes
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
    // Download updates in the background and install them when the app closes (default on;
    // needs autoCheck, and an installed copy).
    bool autoInstall() const;
    void setAutoInstall(bool on);
    bool installedCopy() const { return installed_; }
    bool installRequested() const { return installRequested_; }
    bool autoInstallActive() const;  // an installed copy, with automatic checks and installs on
    QString lastChecked() const;

    Q_INVOKABLE void checkNow();
    // What the automatic checks run: no "checking" state, and a failed check keeps the state an
    // earlier check found (see check()).
    void backgroundCheck();
    // Automatic checks run this often while the app is open, looking every kTickMinutes.
    static constexpr int kCheckEveryMinutes = 60, kTickMinutes = 10;
    // Whether an automatic check is due, given lastChecked (ISO time, possibly empty).
    static bool checkDue(const QString& lastChecked, const QDateTime& now);
    // Install now: downloads the update if needed, then asks the app to close (quitRequested);
    // finish() starts the installer, which reopens the app. Refused, with the reason in error(),
    // while Premiere, Media Encoder or another Reflekt app runs.
    Q_INVOKABLE void install();
    // Called once the app's event loop has ended: starts the verified installer when install()
    // asked for it, or when updates install automatically and nothing blocks it. True if started.
    bool finish();
    // Screenshot and measuring runs: no checks, no network.
    void stopAutomaticChecks() { timer_.stop(); }
    // Self-test screenshots only: shows the update UI in a state ("available", "ready") without a check.
    void setPreview(const QString& state, const QString& version);

    // Test hooks: whether an Adobe host blocks installing; the other Reflekt apps that run;
    // called instead of starting the installer; where the shared settings (an INI file) and the
    // downloads go.
    std::function<bool()> hostRunning;
    std::function<QStringList()> otherAppsRunning;
    std::function<void(const QString& setupPath, const QString& args)> launchHook;
    void setInstalledCopy(bool on) { installed_ = on; emit changed(); }
    static QString settingsFile, downloadDir;
    QString downloadedPath() const { return downloaded_; }

signals:
    void changed();
    void quitRequested();  // install() has what it needs: the app should close now

private:
    void setState(const QString& s, const QString& err = {});
    void download();
    void check(bool quiet);
    QString blockedBy() const;  // why the installer can't run now, or empty

    QString restartApp_, url_, key_, version_;
    QString state_ = "idle", error_, downloaded_;
    UpdateManifest manifest_;
    double progress_ = 0;
    bool installed_ = false, installRequested_ = false, sessionEnding_ = false;
    bool checking_ = false, loud_ = false, startupChecked_ = false;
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
