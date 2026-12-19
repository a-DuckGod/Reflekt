#include "App.h"

#include "Core.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QtConcurrent/QtConcurrent>

using studio::Core;

namespace transcode {

App::App(QObject* parent) : QObject(parent) {
    if (coreOk()) Core::instance().syncLibrary();  // a fresh install has the built-in scenes here too
    rescanScenes();
    rescanTimer_.setSingleShot(true);
    rescanTimer_.setInterval(150);
    connect(&rescanTimer_, &QTimer::timeout, this, &App::rescanScenes);
    if (coreOk()) {
        storeWatcher_.addPath(Core::instance().storeDir() + "/scenes");
        connect(&storeWatcher_, &QFileSystemWatcher::directoryChanged, this, [this] { rescanTimer_.start(); });
    }
    tickTimer_.setInterval(250);
    connect(&tickTimer_, &QTimer::timeout, this, &App::tick);
    tickTimer_.start();
    toastTimer_.setSingleShot(true);
    toastTimer_.setInterval(3500);
    connect(&toastTimer_, &QTimer::timeout, this, [this] { toast_.clear(); emit toastChanged(); });

    connect(&watch_, &WatchFolders::fileReady, this, [this](const QString& path, const QString& entryId) {
        QJsonObject e = watch_.entry(entryId);
        addPaths({path}, e["sceneId"].toString(), entryId);
        setRunning(true);  // a watch folder only makes sense if it runs on its own
    });
}

App::~App() {
    for (auto* t : active_) rk_transcode_destroy(t);  // cancels and waits
}

bool App::coreOk() const { return Core::instance().ok(); }
QString App::coreError() const { return Core::instance().error(); }

// ---------------------------------------------------------------- settings
QString App::defaultScene() const {
    QString id = QSettings().value("defaultScene").toString();
    if (scenes_.isEmpty()) return {};
    for (const auto& scene : scenes_)
        if (scene.toMap()["id"].toString() == id) return id;
    return scenes_.first().toMap()["id"].toString();
}
void App::setDefaultScene(const QString& id) { QSettings().setValue("defaultScene", id); emit settingsChanged(); }
QString App::outputMode() const { return QSettings().value("outputMode", "source").toString(); }
void App::setOutputMode(const QString& m) { QSettings().setValue("outputMode", m); emit settingsChanged(); }
QString App::outputFolder() const { return QSettings().value("outputFolder").toString(); }
void App::setOutputFolder(const QString& f) { QSettings().setValue("outputFolder", f.isEmpty() ? QString() : QDir::cleanPath(f)); emit settingsChanged(); }
QString App::namePattern() const { return QSettings().value("namePattern", "{name}").toString(); }
void App::setNamePattern(const QString& p) { QSettings().setValue("namePattern", p); emit settingsChanged(); }
int App::parallel() const { return std::clamp(QSettings().value("parallel", 1).toInt(), 1, 4); }
void App::setParallel(int n) { QSettings().setValue("parallel", std::clamp(n, 1, 4)); emit settingsChanged(); }
QString App::gpuDecode() const {
    const QString m = QSettings().value("gpuDecodeMode", "hevc").toString();
    return m == "never" || m == "always" ? m : "hevc";
}
void App::setGpuDecode(const QString& mode) { QSettings().setValue("gpuDecodeMode", mode); emit settingsChanged(); }
QString App::theme() const { return QSettings().value("theme", "system").toString(); }
void App::setTheme(const QString& t) { QSettings().setValue("theme", t); emit settingsChanged(); }
QString App::language() const { return QSettings().value("language", "en").toString(); }
void App::setLanguage(const QString& l) {
    if (l == language()) return;
    QSettings().setValue("language", l);
    emit settingsChanged();
    emit languageChangeRequested(l);
}
void App::setMicaActive(bool m) { mica_ = m; emit settingsChanged(); }
QVariantMap App::ffmpeg() const { return Core::instance().systemInfo()["ffmpeg"].toObject().toVariantMap(); }
void App::setPage(const QString& p) { if (p != page_) { page_ = p; emit pageChanged(); } }
void App::setRunning(bool r) {
    if (r == running_) return;
    running_ = r;
    emit runningChanged();
}

void App::rescanScenes() {
    QVariantList rows;
    for (const auto& v : Core::instance().listScenes()) {
        QJsonObject s = Core::instance().readScene(v.toObject()["id"].toString());
        if (s.isEmpty()) continue;
        studio::Validation val = Core::instance().validate(s);
        rows << QVariantMap{{"id", s["id"].toString()}, {"name", s["name"].toString()}, {"description", s["description"].toString()},
                            {"summary", val.summary}, {"extension", val.extension}};
    }
    std::sort(rows.begin(), rows.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap()["name"].toString().localeAwareCompare(b.toMap()["name"].toString()) < 0;
    });
    scenes_ = rows;
    emit scenesChanged();
    emit settingsChanged();  // defaultScene may resolve differently now
}

QString App::sceneName(const QString& id) const {
    for (auto& v : scenes_)
        if (v.toMap()["id"].toString() == id) return v.toMap()["name"].toString();
    return {};
}

QString App::outputPreview(const QString& sceneId) const {
    QString ext = "mkv";
    for (auto& v : scenes_)
        if (v.toMap()["id"].toString() == sceneId) {
            const QString e = v.toMap()["extension"].toString();
            if (!e.isEmpty()) ext = e;
            break;
        }
    OutputRule rule{outputMode(), outputFolder(), namePattern()};
    QString src = rule.mode == "folder" && !rule.folder.isEmpty() ? QStringLiteral("C:/clip.mov") : QStringLiteral("C:/Videos/clip.mov");
    return QFileInfo(outputPathFor(src, sceneName(sceneId), ext, rule, QDateTime::currentDateTime(), [](const QString&) { return false; })).fileName();
}

QString App::urlToLocalPath(const QUrl& url) const { return url.toLocalFile(); }

// ---------------------------------------------------------------- queue
void App::addUrls(const QList<QUrl>& urls) {
    QStringList paths;
    for (auto& u : urls) paths << u.toLocalFile();
    addPaths(paths);
}

void App::addPaths(const QStringList& paths, const QString& sceneId, const QString& origin) {
    QStringList files;
    for (const QString& p : paths) {
        QFileInfo fi(p);
        if (fi.isDir()) {
            QDirIterator it(p, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                QString f = it.next();
                if (isMediaFile(f)) files << f;
            }
        } else if (fi.isFile()) {
            files << fi.absoluteFilePath();
        }
    }
    files.sort(Qt::CaseInsensitive);
    for (const QString& f : files) {
        Job j;
        j.source = QDir::cleanPath(f);
        j.sceneId = sceneId.isEmpty() ? defaultScene() : sceneId;
        j.origin = origin;
        j.state = Job::Probing;
        int id = jobs_.add(j);
        probe(id, j.source);
    }
    if (files.size() > 1 || (files.size() == 1 && origin.isEmpty()))
        showToast(tr("Added %n file(s).", "", int(files.size())));
    else if (files.isEmpty() && origin.isEmpty())
        showToast(tr("No media files found there."));
}

void App::probe(int id, const QString& path) {
    QPointer<App> self(this);
    (void)QtConcurrent::run([self, id, path] {
        rk_context* ctx = Core::instance().ctx();
        QString info, error;
        double duration = 0;
        if (!ctx) error = QObject::tr("The Reflekt core isn't running.");
        else if (const char* j = rk_media_probe_json(ctx, path.toUtf8().constData())) {
            QJsonObject o = QJsonDocument::fromJson(j).object();
            duration = o["durationSec"].toDouble();
            QStringList parts;
            if (o["video"].isObject()) {
                QJsonObject v = o["video"].toObject();
                parts << QString("%1 %2×%3 %4 fps %5-bit").arg(v["codec"].toString()).arg(v["width"].toInt()).arg(v["height"].toInt())
                             .arg(QString::number(v["fps"].toDouble(), 'g', 4)).arg(v["bitDepth"].toInt());
                QString trc = v["colorTransfer"].toString();
                if (trc == "smpte2084") parts << "HDR10";
                else if (trc == "arib-std-b67") parts << "HLG";
            }
            for (const auto& a : o["audio"].toArray())
                parts << QString("%1 %2").arg(a.toObject()["codec"].toString(), a.toObject()["layout"].toString());
            int secs = int(duration + 0.5);
            parts << QString("%1:%2:%3").arg(secs / 3600).arg(secs / 60 % 60, 2, 10, QChar('0')).arg(secs % 60, 2, 10, QChar('0'));
            info = parts.join(" · ");
        } else {
            error = QString::fromUtf8(rk_context_last_error(ctx));
        }
        QMetaObject::invokeMethod(qApp, [self, id, info, error, duration] {
            if (!self) return;
            Job* j = self->jobs_.find(id);
            if (!j || j->state != Job::Probing) return;
            j->info = info;
            j->durationSec = duration;
            j->error = error;
            j->state = error.isEmpty() ? Job::Pending : Job::Failed;
            if (!error.isEmpty() && !j->origin.isEmpty()) self->watch_.markHandled(j->source);
            self->jobs_.changed(id);
        });
    });
}

void App::setJobScene(int id, const QString& sceneId) {
    if (Job* j = jobs_.find(id); j && (j->state == Job::Pending || j->state == Job::Probing)) {
        j->sceneId = sceneId;
        jobs_.changed(id);
    }
}

void App::cancelJob(int id) {
    Job* j = jobs_.find(id);
    if (!j) return;
    if (j->state == Job::Running) {
        if (auto* t = active_.value(id)) rk_transcode_cancel(t);
    } else if (j->state == Job::Pending || j->state == Job::Probing) {
        j->state = Job::Cancelled;
        jobs_.changed(id);
    }
}

void App::retryJob(int id) {
    Job* j = jobs_.find(id);
    if (!j || j->state == Job::Running || j->state == Job::Probing) return;
    j->state = Job::Probing;
    j->error.clear();
    j->progress = 0;
    j->fps = 0;
    j->frames = 0;
    j->bytes = 0;
    j->pass = 1;
    j->passes = 1;
    j->gpuDecode = false;
    j->started = {};
    j->finished = {};
    j->output.clear();
    jobs_.changed(id);
    probe(id, j->source);
}

void App::removeJob(int id) {
    Job* j = jobs_.find(id);
    if (!j || j->state == Job::Running) return;
    jobs_.remove(id);
}

void App::clearFinished() { jobs_.removeFinished(); }

void App::cancelAll() {
    setRunning(false);
    for (auto& j : jobs_.jobs()) cancelJob(j.id);
}

void App::revealOutput(int id) {
    Job* j = jobs_.find(id);
    if (!j || j->output.isEmpty()) return;
    QFileInfo fi(j->output);
    if (fi.exists()) QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(fi.absoluteFilePath())});
    else QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
}

void App::openLogFolder() {
    QDir().mkpath(Core::instance().logDir());
    QDesktopServices::openUrl(QUrl::fromLocalFile(Core::instance().logDir()));
}

void App::openInStudio(const QString& sceneId) {
    QString exe = QCoreApplication::applicationDirPath() + "/ReflektStudio.exe";
    if (!QFileInfo::exists(exe)) {
        showToast(tr("Reflekt Studio isn't installed next to Reflekt Transcode."));
        return;
    }
    QProcess::startDetached(exe, {"--scene", sceneId});
}

void App::copyText(const QString& text) {
    QGuiApplication::clipboard()->setText(text);
    showToast(tr("Copied to the clipboard."));
}

void App::showToast(const QString& text) {
    toast_ = text;
    emit toastChanged();
    toastTimer_.start();
}

QJsonObject App::watchEntryFor(const Job& j) const { return j.origin.isEmpty() ? QJsonObject() : watch_.entry(j.origin); }

bool App::startJob(Job& j) {
    rk_context* ctx = Core::instance().ctx();
    QJsonObject sceneJson = Core::instance().readScene(j.sceneId);
    if (sceneJson.isEmpty()) {
        j.state = Job::Failed;
        j.error = tr("The scene for this file no longer exists. Pick another one and retry.");
        return false;
    }
    rk_scene* sc = nullptr;
    if (rk_scene_load_json(ctx, QJsonDocument(sceneJson).toJson(QJsonDocument::Compact).constData(), &sc) != RK_OK) {
        j.state = Job::Failed;
        j.error = QString::fromUtf8(rk_context_last_error(ctx));
        return false;
    }
    // Output: the watch folder's rule for files that came from one, else the window's.
    QJsonObject we = watchEntryFor(j);
    OutputRule rule = we.isEmpty() ? OutputRule{outputMode(), outputFolder(), namePattern()}
                                   : OutputRule{we["outputMode"].toString(), we["outputFolder"].toString(), namePattern()};
    if (rule.mode == "folder" && !rule.folder.isEmpty()) QDir().mkpath(rule.folder);
    QString ext = QString::fromUtf8(rk_scene_primary_extension(sc));
    QSet<QString> taken;
    for (auto& o : jobs_.jobs())
        if (o.state == Job::Running && !o.output.isEmpty()) taken.insert(QFileInfo(o.output).absoluteFilePath().toCaseFolded());
    j.output = outputPathFor(j.source, sceneJson["name"].toString(), ext.isEmpty() ? "mkv" : ext, rule,
                             QDateTime::currentDateTime(),
                             [&](const QString& p) { return QFileInfo::exists(p) || taken.contains(QFileInfo(p).absoluteFilePath().toCaseFolded()); });
    watch_.ignorePath(j.output);

    QByteArray in = QDir::toNativeSeparators(j.source).toUtf8(), out = QDir::toNativeSeparators(j.output).toUtf8();
    rk_transcode_desc d{sizeof d};
    d.scene = sc;
    d.input_path = in.constData();
    d.output_path = out.constData();
    const QString gpu = gpuDecode();
    d.flags = gpu == "always" ? RK_TRANSCODE_HW_DECODE : gpu == "hevc" ? RK_TRANSCODE_HW_DECODE_HEVC : 0;
    rk_transcode* t = nullptr;
    rk_result r = rk_transcode_start(ctx, &d, &t);
    rk_scene_destroy(sc);
    if (r != RK_OK) {
        j.state = Job::Failed;
        j.error = tr("Could not start (error %1).").arg(int(r));
        return false;
    }
    active_.insert(j.id, t);
    j.state = Job::Running;
    j.started = QDateTime::currentDateTime();
    j.progress = 0;
    return true;
}

void App::finishJob(Job& j, rk_transcode* t) {
    rk_result r = rk_transcode_wait(t);
    rk_transcode_status s{sizeof s};
    rk_transcode_get_status(t, &s);
    j.fps = s.encode_fps;
    j.frames = s.frames_encoded;
    j.bytes = s.bytes_written;
    j.finished = QDateTime::currentDateTime();
    if (r == RK_OK) {
        j.state = Job::Done;
        j.progress = 1;
        QFileInfo fo(j.output);
        if (fo.exists()) j.bytes = fo.size();
    } else if (r == RK_E_CANCELLED) {
        j.state = Job::Cancelled;
    } else {
        j.state = Job::Failed;
        j.error = QString::fromUtf8(rk_transcode_last_error(t));
    }
    rk_transcode_destroy(t);
    if (!j.origin.isEmpty() && j.state != Job::Cancelled) {
        QJsonObject we = watchEntryFor(j);
        const QString source = j.source;
        // Keep both sides out of future watch scans.  This is especially important
        // for "next to source" outputs after the app restarts, when ignored_ is empty.
        watch_.markHandled(source);
        if (j.state == Job::Done && !j.output.isEmpty()) watch_.markHandled(j.output);
        if (j.state == Job::Done && we["afterSuccess"].toString() == "move") {
            QDir done(we["folder"].toString() + "/Done");
            done.mkpath(".");
            const QFileInfo sfi(j.source);
            QString dest = done.filePath(sfi.fileName());
            const QString base = sfi.completeBaseName();
            const QString suffix = sfi.suffix();
            for (int i = 2; QFileInfo::exists(dest) && i < 10000; ++i) {
                const QString n = QString("%1 (%2)").arg(base, QString::number(i));
                dest = done.filePath(suffix.isEmpty() ? n : n + "." + suffix);
            }
            if (QFile::rename(j.source, dest)) {
                watch_.ignorePath(dest);
                j.source = dest;
            }
        }
    }
}

void App::tick() {
    // Progress and completion of running jobs.
    for (auto it = active_.begin(); it != active_.end();) {
        Job* j = jobs_.find(it.key());
        rk_transcode_status s{sizeof s};
        rk_transcode_get_status(it.value(), &s);
        if (!j) {
            rk_transcode_destroy(it.value());
            it = active_.erase(it);
            continue;
        }
        j->progress = s.fraction;
        j->fps = s.encode_fps;
        j->frames = s.frames_encoded;
        j->bytes = s.bytes_written;
        j->pass = s.passes > 1 ? s.pass : 1;
        j->gpuDecode = s.gpu_decode != 0;
        j->passes = s.passes > 1 ? s.passes : 1;
        if (s.state != RK_TRANSCODE_RUNNING) {
            rk_transcode* t = it.value();
            it = active_.erase(it);
            finishJob(*j, t);
        } else {
            ++it;
        }
        jobs_.changed(j->id);
    }
    // Start what fits.
    if (!running_ || !coreOk()) return;
    for (const Job& cj : jobs_.jobs()) {
        if (active_.size() >= parallel()) break;
        if (cj.state != Job::Pending) continue;
        Job* j = jobs_.find(cj.id);
        startJob(*j);
        jobs_.changed(j->id);
    }
    if (active_.isEmpty() && jobs_.pending() == 0 && jobs_.probing() == 0 && jobs_.rowCount() > 0 && watch_.entries().isEmpty()) {
        setRunning(false);  // queue finished (with watch folders it keeps waiting)
        showToast(tr("Queue finished: %1 done, %2 failed.").arg(jobs_.done()).arg(jobs_.failed()));
    }
}

}  // namespace transcode
