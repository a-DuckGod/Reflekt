#include "Updater.h"

#include <reflekt/product_config.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrent>

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <memory>

namespace studio {

namespace {

struct HttpCloser { void operator()(HINTERNET h) const { if (h) WinHttpCloseHandle(h); } };
using Http = std::unique_ptr<void, HttpCloser>;

QString winErr(const char* what) { return QString("%1 failed (Windows error %2)").arg(what).arg(GetLastError()); }

// Settings shared by Studio and Transcode (one "check for updates" switch).
QSettings shared() { return QSettings(QSettings::NativeFormat, QSettings::UserScope, REFLEKT_VENDOR, "Updates"); }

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

Updater::Updater(const QString& restartApp, QObject* parent, const QString& url, const QString& publicKey)
    : QObject(parent), restartApp_(restartApp), url_(url.isNull() ? QString(REFLEKT_UPDATE_URL) : url),
      key_(publicKey.isNull() ? QString(REFLEKT_UPDATE_PUBKEY) : publicKey), version_(REFLEKT_VERSION) {
    // Automatic checks: shortly after start, then daily while the app stays open.
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (configured() && autoCheck() && state_ != "downloading") checkNow();
        timer_.start(24 * 3600 * 1000);
    });
    if (configured()) timer_.start(15000);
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
QString Updater::lastChecked() const { return shared().value("lastChecked").toString(); }

void Updater::setState(const QString& s, const QString& err) {
    state_ = s;
    error_ = err;
    emit changed();
}

void Updater::checkNow() {
    if (!configured() || state_ == "checking" || state_ == "downloading") return;
    setState("checking");
    QPointer<Updater> self(this);
    const QUrl url(url_);
    const QByteArray key = key_.toLatin1();
    const QString current = version_;
    work_ = QtConcurrent::run([self, url, key, current] {
        QString err;
        QByteArray manifest = httpGet(url, &err);
        QByteArray sig = manifest.isEmpty() ? QByteArray() : httpGet(QUrl(url.toString() + ".sig"), &err);
        UpdateManifest m;
        if (!manifest.isEmpty() && !sig.isEmpty() && verifySignature(manifest, sig, key, &err)) {
            m = parseManifest(manifest);
            if (!m.valid) err = m.error;
        }
        QMetaObject::invokeMethod(qApp, [self, m, err, current] {
            if (!self) return;
            shared().setValue("lastChecked", QDateTime::currentDateTime().toString(Qt::ISODate));
            if (!m.valid) return self->setState("error", err);
            self->manifest_ = m;
            self->setState(compareVersions(m.version, current) > 0 ? "available" : "upToDate");
        });
    });
}

void Updater::install() {
    if (state_ != "available") return;
    if (hostRunning ? hostRunning() : adobeHostRunning()) {
        setState("available", tr("Close Premiere Pro and Media Encoder first: they keep the exporter file in use."));
        return;
    }
    setState("downloading");
    progress_ = 0;
    QPointer<Updater> self(this);
    const UpdateManifest m = manifest_;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/Reflekt-update";
    QDir().mkpath(dir);
    const QString file = dir + "/Reflekt-" + m.version + "-setup.exe";
    work_ = QtConcurrent::run([self, m, file, this] {
        QString err;
        httpGet(m.url, &err, file, [&](qint64 got, qint64 total) {
            const double p = total > 0 ? double(got) / total : (m.size > 0 ? double(got) / m.size : 0);
            QMetaObject::invokeMethod(qApp, [self, p] { if (self) { self->progress_ = p; emit self->changed(); } });
            return !cancel_.load();
        });
        if (err.isEmpty()) {
            QByteArray h = sha256File(file, &err);
            if (err.isEmpty() && h != m.sha256) err = tr("The download doesn't match the signed checksum; it was deleted.");
        }
        if (!err.isEmpty()) QFile::remove(file);
        QMetaObject::invokeMethod(qApp, [self, file, err] {
            if (!self) return;
            if (!err.isEmpty()) return self->setState("error", err);
            self->downloaded_ = file;
            if (self->launchHook) {
                self->launchHook(file);
                return self->setState("idle");
            }
            // Silent install with the previous choices; setup asks for elevation (one UAC prompt),
            // closes the apps through the Restart Manager and reopens this one.
            const QString args = "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /RESTARTAPP=" + self->restartApp_;
            HINSTANCE r = ShellExecuteW(nullptr, L"open", reinterpret_cast<const wchar_t*>(file.utf16()),
                                        reinterpret_cast<const wchar_t*>(args.utf16()), nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(r) <= 32) return self->setState("error", tr("The installer could not be started."));
            emit self->quitRequested();
        });
    });
}

}  // namespace studio
