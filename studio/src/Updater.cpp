#include "Updater.h"

#include <reflekt/product_config.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPointer>
#include <QSessionManager>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrent>

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <memory>

namespace studio {

namespace {

struct HttpCloser { void operator()(HINTERNET h) const { if (h) WinHttpCloseHandle(h); } };
using Http = std::unique_ptr<void, HttpCloser>;

QString winErr(const char* what) { return QString("%1 failed (Windows error %2)").arg(what).arg(GetLastError()); }

// Settings shared by Studio and Transcode (one set of update switches). Tests use an INI file.
QSettings shared() {
    if (!Updater::settingsFile.isEmpty()) return QSettings(Updater::settingsFile, QSettings::IniFormat);
    return QSettings(QSettings::NativeFormat, QSettings::UserScope, REFLEKT_VENDOR, "Updates");
}

// Where installers are downloaded; Studio and Transcode share it.
QString updateDir() {
    if (!Updater::downloadDir.isEmpty()) return Updater::downloadDir;
    return QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/Reflekt-update";
}

// The other Reflekt programs that run now (the installer replaces their files), by display name.
QStringList otherReflektApps() {
    static const QList<QPair<QString, QString>> names = {{"reflektstudio.exe", "Reflekt Studio"},
                                                         {"reflekttranscode.exe", "Reflekt Transcode"},
                                                         {"reflekt-cli.exe", "reflekt-cli"},
                                                         {"reflekt-encoder.exe", "reflekt-encoder"}};
    QStringList found;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W pe{sizeof pe};
    const DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == self) continue;
        const QString n = QString::fromWCharArray(pe.szExeFile).toLower();
        for (const auto& [exe, label] : names)
            if (n == exe && !found.contains(label)) found << label;
    }
    CloseHandle(snap);
    return found;
}

}  // namespace

QByteArray httpGet(const QUrl& url, QString* err, const QString& sinkPath, const std::function<bool(qint64, qint64)>& progress) {
    auto fail = [&](const QString& m) {
        if (err) *err = m;
        return QByteArray();
    };
    if (!allowedUrl(url)) return fail(QObject::tr("Only HTTPS update addresses are allowed."));
    Http session(WinHttpOpen(L"Reflekt-Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                             WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return fail(winErr("WinHttpOpen"));
    WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    const bool https = url.scheme() == "https";
    INTERNET_PORT port = url.port(https ? 443 : 80);
    Http conn(WinHttpConnect(session.get(), reinterpret_cast<const wchar_t*>(url.host().utf16()), port, 0));
    if (!conn) return fail(winErr("WinHttpConnect"));
    QString path = url.path(QUrl::FullyEncoded) + (url.hasQuery() ? "?" + url.query(QUrl::FullyEncoded) : "");
    if (path.isEmpty()) path = "/";
    Http req(WinHttpOpenRequest(conn.get(), L"GET", reinterpret_cast<const wchar_t*>(path.utf16()), nullptr, WINHTTP_NO_REFERER,
                                WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0));
    if (!req) return fail(winErr("WinHttpOpenRequest"));
    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr))
        return fail(QObject::tr("Cannot reach %1 (Windows error %2).").arg(url.host()).arg(GetLastError()));
    DWORD status = 0, len = sizeof status;
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return fail(QObject::tr("%1 answered HTTP %2.").arg(url.toString()).arg(status));
    qint64 total = -1;
    wchar_t clen[32] = {};
    DWORD clsize = sizeof clen;
    if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clen, &clsize, WINHTTP_NO_HEADER_INDEX))
        total = QString::fromWCharArray(clen).toLongLong();

    QFile sink(sinkPath);
    if (!sinkPath.isEmpty() && !sink.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(QObject::tr("Cannot write %1").arg(sinkPath));
    QByteArray body;
    qint64 got = 0;
    std::vector<char> buf(1 << 16);
    while (true) {
        DWORD n = 0;
        if (!WinHttpReadData(req.get(), buf.data(), (DWORD)buf.size(), &n)) return fail(winErr("WinHttpReadData"));
        if (n == 0) break;
        got += n;
        if (sinkPath.isEmpty()) {
            body.append(buf.data(), n);
            if (body.size() > 1 << 20) return fail(QObject::tr("The update information is too large."));  // a manifest is a few KB
        } else if (sink.write(buf.data(), n) != n) {
            return fail(QObject::tr("Cannot write %1").arg(sinkPath));
        }
        if (progress && !progress(got, total)) return fail(QObject::tr("Cancelled."));
    }
    return body;
}

void HttpAbort::abort() {
    std::lock_guard lk(m_);
    aborted_ = true;
    if (request_) WinHttpCloseHandle(request_);  // the blocked WinHTTP call returns with an error
    request_ = nullptr;
}

bool HttpAbort::attach(void* request) {
    std::lock_guard lk(m_);
    if (aborted_) return false;
    request_ = request;
    return true;
}

void* HttpAbort::detach() {
    std::lock_guard lk(m_);
    void* r = request_;
    request_ = nullptr;
    return r;
}

QByteArray httpPost(const QUrl& url, const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers, int timeoutMs,
                    int* status, QString* err, HttpAbort* abort) {
    if (status) *status = 0;
    auto fail = [&](const QString& m) {
        if (err) *err = m;
        return QByteArray();
    };
    if (!allowedUrl(url)) return fail(QObject::tr("Only HTTPS addresses are allowed."));
    Http session(WinHttpOpen(L"ReflektStudio", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return fail(winErr("WinHttpOpen"));
    timeoutMs = std::max(timeoutMs, 1000);
    WinHttpSetTimeouts(session.get(), std::min(timeoutMs, 10000), std::min(timeoutMs, 10000), timeoutMs, timeoutMs);
    const bool https = url.scheme() == "https";
    INTERNET_PORT port = url.port(https ? 443 : 80);
    Http conn(WinHttpConnect(session.get(), reinterpret_cast<const wchar_t*>(url.host().utf16()), port, 0));
    if (!conn) return fail(winErr("WinHttpConnect"));
    QString path = url.path(QUrl::FullyEncoded) + (url.hasQuery() ? "?" + url.query(QUrl::FullyEncoded) : "");
    if (path.isEmpty()) path = "/";
    HINTERNET raw = WinHttpOpenRequest(conn.get(), L"POST", reinterpret_cast<const wchar_t*>(path.utf16()), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0);
    if (!raw) return fail(winErr("WinHttpOpenRequest"));
    // The request handle belongs to `abort` while attached: whoever detaches it closes it.
    if (abort && !abort->attach(raw)) {
        WinHttpCloseHandle(raw);
        return fail(QObject::tr("Cancelled."));
    }
    struct Release {
        HINTERNET h;
        HttpAbort* a;
        ~Release() {
            HINTERNET mine = a ? a->detach() : h;
            if (mine) WinHttpCloseHandle(mine);
        }
    } release{raw, abort};
    auto cancelled = [&] { return abort && abort->aborted(); };

    QString extra;
    for (const auto& [k, v] : headers) extra += QString::fromLatin1(k) + ": " + QString::fromUtf8(v) + "\r\n";
    if (!WinHttpSendRequest(raw, extra.isEmpty() ? WINHTTP_NO_ADDITIONAL_HEADERS : reinterpret_cast<const wchar_t*>(extra.utf16()),
                            extra.isEmpty() ? 0 : DWORD(-1), const_cast<char*>(body.constData()), DWORD(body.size()), DWORD(body.size()), 0) ||
        !WinHttpReceiveResponse(raw, nullptr)) {
        const DWORD e = GetLastError();
        if (cancelled()) return fail(QObject::tr("Cancelled."));
        if (e == ERROR_WINHTTP_TIMEOUT) return fail(QObject::tr("%1 did not answer in time.").arg(url.host()));
        return fail(QObject::tr("Cannot reach %1 (Windows error %2).").arg(url.host()).arg(e));
    }
    if (cancelled()) return fail(QObject::tr("Cancelled."));  // abort() closed the handle just now
    DWORD code = 0, len = sizeof code;
    WinHttpQueryHeaders(raw, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len,
                        WINHTTP_NO_HEADER_INDEX);
    QByteArray out;
    std::vector<char> buf(1 << 16);
    while (true) {
        DWORD n = 0;
        if (!WinHttpReadData(raw, buf.data(), (DWORD)buf.size(), &n))
            return fail(cancelled() ? QObject::tr("Cancelled.") : QObject::tr("The answer from %1 was cut off.").arg(url.host()));
        if (n == 0) break;
        out.append(buf.data(), n);
        if (out.size() > 1 << 20) return fail(QObject::tr("The answer from %1 is too large.").arg(url.host()));
    }
    if (status) *status = int(code);
    return out;
}

bool adobeHostRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{sizeof pe};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        QString n = QString::fromWCharArray(pe.szExeFile).toLower();
        found = n == "adobe premiere pro.exe" || n == "adobe media encoder.exe" || n == "pproheadless.exe";
    }
    CloseHandle(snap);
    return found;
}

QString Updater::settingsFile, Updater::downloadDir;

Updater::Updater(const QString& restartApp, QObject* parent, const QString& url, const QString& publicKey)
    : QObject(parent), restartApp_(restartApp), url_(url.isNull() ? QString(REFLEKT_UPDATE_URL) : url),
      key_(publicKey.isNull() ? QString(REFLEKT_UPDATE_PUBKEY) : publicKey), version_(REFLEKT_VERSION) {
    // setup.exe puts its uninstaller next to bin\: a build folder has none.
    installed_ = !QDir(QCoreApplication::applicationDirPath() + "/..").entryList({"unins*.exe"}, QDir::Files).isEmpty();
    // Logging off, shutting down, or an installer closing us through the Restart Manager:
    // no installer then (finish() also asks Windows).
    if (auto* g = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
        connect(g, &QGuiApplication::commitDataRequest, this, [this](QSessionManager&) { sessionEnding_ = true; });
    // Automatic checks: shortly after start, then every hour while the app stays open. The timer
    // looks every 10 minutes, so a PC that slept checks soon after it wakes, and Studio and
    // Transcode open together share one check (lastChecked is in the shared settings).
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this] {
        const bool first = !startupChecked_;
        startupChecked_ = true;
        if (configured() && autoCheck() && (first || checkDue(lastChecked(), QDateTime::currentDateTime())))
            backgroundCheck();
        timer_.start(kTickMinutes * 60 * 1000);
    });
    if (configured()) timer_.start(15000);
}

bool Updater::checkDue(const QString& lastChecked, const QDateTime& now) {
    const QDateTime last = QDateTime::fromString(lastChecked, Qt::ISODate);
    if (!last.isValid()) return true;
    const qint64 ago = last.secsTo(now);
    // A last check "in the future" means the clock moved back: check rather than wait it out.
    return ago < -60 || ago >= kCheckEveryMinutes * 60;
}

Updater::~Updater() {
    cancel_ = true;
    work_.waitForFinished();
}

QString Updater::currentVersion() const { return version_; }
bool Updater::autoCheck() const { return shared().value("autoCheck", true).toBool(); }
void Updater::setAutoCheck(bool on) {
    shared().setValue("autoCheck", on);
    emit changed();
}
bool Updater::autoInstall() const { return shared().value("autoInstall", true).toBool(); }
void Updater::setAutoInstall(bool on) {
    shared().setValue("autoInstall", on);
    emit changed();
    if (on && autoInstallActive() && state_ == "available") download();  // what's already found starts downloading
}
bool Updater::autoInstallActive() const { return installed_ && autoCheck() && autoInstall(); }
QString Updater::lastChecked() const { return shared().value("lastChecked").toString(); }

void Updater::setState(const QString& s, const QString& err) {
    state_ = s;
    error_ = err;
    emit changed();
}

void Updater::setPreview(const QString& state, const QString& version) {
    manifest_ = UpdateManifest{};
    manifest_.version = version;
    manifest_.notes = "Preview of the update controls.";
    setState(state);
}

void Updater::checkNow() { check(false); }
void Updater::backgroundCheck() { check(true); }

// quiet (the automatic checks): the state stays as it is while checking, so the Update button
// doesn't blink every hour, and a check that fails (offline for a moment) keeps what an earlier
// check found. Check now shows "Checking…" and any error.
void Updater::check(bool quiet) {
    if (!configured() || state_ == "checking" || state_ == "downloading") return;
    if (checking_) {  // Check now during a background check: that check now reports like this one
        if (!quiet) loud_ = true, setState("checking");
        return;
    }
    const QString before = state_;
    checking_ = true;
    loud_ = !quiet;
    if (!quiet) setState("checking");
    QPointer<Updater> self(this);
    const QUrl url(url_);
    const QByteArray key = key_.toLatin1();
    const QString current = version_;
    work_ = QtConcurrent::run([self, url, key, current, before] {
        // Installers of this version or older are done with (an update ran, or was superseded).
        QDir dir(updateDir());
        for (const QString& f : dir.entryList({"Reflekt-*-setup.exe"}, QDir::Files))
            if (compareVersions(f.mid(8, f.size() - 8 - 10), current) <= 0) dir.remove(f);
        for (const QFileInfo& f : dir.entryInfoList({"*.part"}, QDir::Files))  // left by a download that never ended
            if (f.lastModified().secsTo(QDateTime::currentDateTime()) > 24 * 3600) QFile::remove(f.filePath());
        QString err;
        QByteArray manifest = httpGet(url, &err);
        QByteArray sig = manifest.isEmpty() ? QByteArray() : httpGet(QUrl(url.toString() + ".sig"), &err);
        UpdateManifest m;
        if (!manifest.isEmpty() && !sig.isEmpty() && verifySignature(manifest, sig, key, &err)) {
            m = parseManifest(manifest);
            if (!m.valid) err = m.error;
        }
        QMetaObject::invokeMethod(qApp, [self, m, err, current, before] {
            if (!self) return;
            self->checking_ = false;
            const bool quiet = !self->loud_;
            shared().setValue("lastChecked", QDateTime::currentDateTime().toString(Qt::ISODate));
            const bool haveReady = before == "ready" && QFile::exists(self->downloaded_);
            if (!m.valid) {
                // Offline for a moment: an installer already downloaded and checked stays ready.
                if (haveReady) return self->setState("ready");
                // A background check keeps what the last good check found.
                if (quiet && (before == "upToDate" || before == "available")) return self->setState(before, self->error_);
                return self->setState("error", err);
            }
            if (compareVersions(m.version, current) <= 0) return self->setState("upToDate");
            if (haveReady && m.version == self->manifest_.version && m.sha256 == self->manifest_.sha256) return self->setState("ready");
            self->manifest_ = m;
            self->downloaded_.clear();
            if (self->installRequested_ || self->autoInstallActive()) return self->download();
            self->setState("available");
        });
    });
}

QString Updater::blockedBy() const {
    if (hostRunning ? hostRunning() : adobeHostRunning())
        return tr("Close Premiere Pro and Media Encoder first: they keep the exporter file in use.");
    const QStringList others = otherAppsRunning ? otherAppsRunning() : otherReflektApps();
    if (!others.isEmpty()) return tr("Close %1 first: the update replaces its files.").arg(others.join(", "));
    return {};
}

void Updater::install() {
    if (state_ != "available" && state_ != "ready" && state_ != "downloading") return;
    if (const QString why = blockedBy(); !why.isEmpty()) {
        error_ = why;  // state unchanged: the update still waits
        emit changed();
        return;
    }
    installRequested_ = true;
    emit changed();
    if (state_ == "ready") emit quitRequested();
    else if (state_ == "available") download();
    // downloading: quitRequested follows once the download is checked
}

void Updater::download() {
    setState("downloading");
    progress_ = 0;
    QPointer<Updater> self(this);
    const UpdateManifest m = manifest_;
    QDir().mkpath(updateDir());
    const QString file = updateDir() + "/Reflekt-" + m.version + "-setup.exe";
    work_ = QtConcurrent::run([self, m, file, this] {
        QString err;
        // Studio and Transcode may fetch the same update at once: each writes its own part file,
        // and the first checked one becomes the installer.
        if (sha256File(file, nullptr) != m.sha256) {
            const QString part = file + "." + QString::number(GetCurrentProcessId()) + ".part";
            httpGet(m.url, &err, part, [&](qint64 got, qint64 total) {
                const double p = total > 0 ? double(got) / total : (m.size > 0 ? double(got) / m.size : 0);
                QMetaObject::invokeMethod(qApp, [self, p] { if (self) { self->progress_ = p; emit self->changed(); } });
                return !cancel_.load();
            });
            if (err.isEmpty() && sha256File(part, &err) != m.sha256 && err.isEmpty())
                err = tr("The download doesn't match the signed checksum; it was deleted.");
            if (err.isEmpty() && sha256File(file, nullptr) != m.sha256) {
                QFile::remove(file);
                if (!QFile::rename(part, file) && sha256File(file, nullptr) != m.sha256) err = tr("Cannot write %1").arg(file);
            }
            QFile::remove(part);
        }
        QMetaObject::invokeMethod(qApp, [self, file, err] {
            if (!self) return;
            if (!err.isEmpty()) {
                self->installRequested_ = false;
                return self->setState("error", err);
            }
            self->downloaded_ = file;
            if (!self->installRequested_) return self->setState("ready");
            // Asked to install: Premiere may have opened meanwhile.
            if (const QString why = self->blockedBy(); !why.isEmpty()) {
                self->installRequested_ = false;
                return self->setState("ready", why);
            }
            self->setState("ready");
            emit self->quitRequested();
        });
    });
}

bool Updater::finish() {
    if (state_ != "ready" || downloaded_.isEmpty()) return false;
    const bool asked = installRequested_;
    if (!asked && !autoInstallActive()) return false;
    if (sessionEnding_ || GetSystemMetrics(SM_SHUTTINGDOWN)) return false;
    if (!blockedBy().isEmpty()) return false;  // installs on a later close
    // It sat in %TEMP% while the app ran: check it again right before it runs elevated.
    if (sha256File(downloaded_, nullptr) != manifest_.sha256) {
        QFile::remove(downloaded_);
        return false;
    }
    // Silent, with the previous choices; setup asks for elevation (one UAC prompt). Reopens the
    // app only when the user asked for the update now.
    QString args = "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS";
    if (asked) args += " /RESTARTAPP=" + restartApp_;
    if (launchHook) {
        launchHook(downloaded_, args);
        return true;
    }
    HINSTANCE r = ShellExecuteW(nullptr, L"open", reinterpret_cast<const wchar_t*>(downloaded_.utf16()),
                                reinterpret_cast<const wchar_t*>(args.utf16()), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

}  // namespace studio
