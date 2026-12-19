#include "Studio.h"

#include "Estimate.h"
#include "JsonDiff.h"
#include "QuickGen.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QUuid>

namespace studio {

namespace {
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower(); }
}  // namespace

Studio::Studio(QQmlEngine* engine, QObject* parent) : QObject(parent), engine_(engine) {
    Core& core = Core::instance();
    if (core.ok()) {
        core.syncLibrary();
        QJsonObject caps = core.capabilities();
        // Keep the lists light for QML (options are fetched per item on demand).
        for (const auto& v : caps["encoders"].toArray()) {
            QJsonObject o = v.toObject();
            o.remove("options");
            QVariantMap m = o.toVariantMap();
            encoderInfoMap_.insert(m["name"].toString(), m);
            encoders_ << std::move(m);
        }
        for (const auto& v : caps["filters"].toArray()) {
            QJsonObject o = v.toObject();
            o.remove("options");
            filters_ << o.toVariantMap();
        }
        for (const auto& v : caps["muxers"].toArray()) {
            QJsonObject o = v.toObject();
            o.remove("options");
            muxers_ << o.toVariantMap();
        }
        ffmpeg_ = caps["ffmpeg"].toObject().toVariantMap();
        system_ = core.systemInfo().toVariantMap();
        for (const char* fam : {"nvenc", "amf", "qsv"}) {
            QStringList ok;
            for (const auto& e : encoders_) {
                const QVariantMap m = e.toMap();
                const QString n = m["name"].toString();
                if (n.endsWith(QString("_") + fam) && m["usable"].toBool()) ok << n.section('_', 0, 0).toUpper();
            }
            hardwareSummary_ << QString("%1 %2").arg(QString(fam).toUpper(), ok.isEmpty() ? QString::fromUtf8("–") : ok.join(" "));
        }
        QDir().mkpath(core.storeDir() + "/scenes");
        watcher_.addPath(core.storeDir() + "/scenes");
    }
    rescanTimer_.setSingleShot(true);
    rescanTimer_.setInterval(150);
    connect(&rescanTimer_, &QTimer::timeout, this, &Studio::rescan);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { rescanTimer_.start(); });
    toastTimer_.setSingleShot(true);
    toastTimer_.setInterval(3500);
    connect(&toastTimer_, &QTimer::timeout, this, [this] { toast_.clear(); emit toastChanged(); });
    rescan();
}

bool Studio::coreOk() const { return Core::instance().ok(); }
QString Studio::coreError() const { return Core::instance().error(); }
QString Studio::storeDir() const { return QDir::toNativeSeparators(Core::instance().storeDir()); }

QVariantList Studio::docs() const {
    QVariantList l;
    for (auto* d : docs_) l << QVariant::fromValue(d);
    return l;
}

void Studio::setCurrentIndex(int i) {
    if (i == current_ || i < -1 || i >= docs_.size()) return;
    current_ = i;
    emit currentChanged();
    saveTabs();
}

void Studio::setPage(const QString& p) {
    if (p == page_) return;
    page_ = p;
    emit pageChanged();
}

void Studio::rescan() {
    scenes_.clear();
    QJsonArray list = Core::instance().listScenes();
    QVariantList rows;
    for (const auto& v : list) rows << v.toObject().toVariantMap();
    std::sort(rows.begin(), rows.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap()["name"].toString().localeAwareCompare(b.toMap()["name"].toString()) < 0;
    });
    scenes_ = rows;
    emit scenesChanged();
    for (auto* d : docs_) d->onStoreChanged();
}

void Studio::refresh() { rescan(); }

QVariantMap Studio::platformNames() const {
    QVariantMap m;
    for (const QString& id : quickPlatforms()) m[id] = quickPlatformName(id);
    return m;
}

bool Studio::welcomeSeen() const { return QSettings().value("ui/welcomeSeen", false).toBool(); }
void Studio::setWelcomeSeen(bool seen) {
    if (seen == welcomeSeen()) return;
    QSettings().setValue("ui/welcomeSeen", seen);
    emit settingsChanged();
}
bool Studio::advancedUi() const { return QSettings().value("ui/advanced", false).toBool(); }
void Studio::setAdvancedUi(bool on) {
    if (on == advancedUi()) return;
    QSettings().setValue("ui/advanced", on);
    emit settingsChanged();
}

QSet<QString> Studio::usableEncoders() const {
    QSet<QString> have;
    for (const auto& e : encoders_)
        if (e.toMap()["usable"].toBool()) have.insert(e.toMap()["name"].toString());
    return have;
}

void Studio::applyLanguage() {
    for (auto* d : docs_) d->retranslate();
    emit languageApplied();
}

QVariantList Studio::library() const {
    if (!libraryLoaded_) const_cast<Studio*>(this)->loadLibrary();
    return library_;
}

void Studio::loadLibrary() {
    const bool alreadyLoaded = libraryLoaded_;
    libraryLoaded_ = true;
    library_.clear();
    QDir dir(Core::instance().libraryDir());
    QSet<QString> usable;
    for (const auto& e : encoders_) if (e.toMap()["usable"].toBool()) usable.insert(e.toMap()["name"].toString());
    for (const auto& fi : dir.entryInfoList({"*.json"}, QDir::Files, QDir::Name)) {
        QFile f(fi.filePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        QJsonObject s = QJsonDocument::fromJson(f.readAll()).object();
        if (s.isEmpty()) continue;
        // A hardware encoder this PC lacks is only missing when nothing stands in for it: the core
        // swaps an NVENC preset to AMF, Quick Sync or the processor (I_ENCODER_FALLBACK).
        Validation v = Core::instance().validate(s);
        QHash<QString, QString> standIn;  // node id -> the encoder that runs instead
        for (const auto& finding : v.findings) {
            const QJsonObject o = finding.toObject();
            if (o["code"].toString() == "I_ENCODER_FALLBACK") standIn.insert(o["nodeId"].toString(), o["replacement"].toString());
        }
        QStringList needs, missing, fallbacks;
        for (const auto& n : s["nodes"].toArray()) {
            QString enc = n.toObject()["data"].toObject()["encoder"].toString();
            if (enc.isEmpty()) continue;
            needs << enc;
            const QString instead = standIn.value(n.toObject()["id"].toString());
            if (!instead.isEmpty()) fallbacks << instead;
            else if (!usable.contains(enc)) missing << enc;
        }
        library_ << QVariantMap{{"id", s["id"].toString()}, {"name", s["name"].toString()}, {"description", s["description"].toString()},
                                {"tags", s["tags"].toArray().toVariantList()}, {"encoders", needs}, {"missing", missing},
                                {"fallbacks", fallbacks}, {"summary", v.summary}, {"category", s["quick"].toObject()["platform"].toString()}};
    }
    if (alreadyLoaded) emit libraryChanged();
}

int Studio::docIndex(const QString& id) const {
    for (int i = 0; i < docs_.size(); ++i) if (docs_[i]->sceneId() == id) return i;
    return -1;
}

void Studio::openScene(const QString& id) {
    int i = docIndex(id);
    if (i < 0) {
        QJsonObject s = Core::instance().readScene(id);
        if (s.isEmpty()) {
            showToast(tr("Scene not found."));
            return;
        }
        auto* d = new SceneDoc(s, this);
        QQmlEngine::setObjectOwnership(d, QQmlEngine::CppOwnership);
        // Our own saves: rescan right away. The directory watcher also fires, but its
        // notifications can arrive late (Windows coalesces timers for background apps).
        connect(d, &SceneDoc::saved, this, &Studio::rescan);
        docs_ << d;
        i = docs_.size() - 1;
        emit docsChanged();
    }
    showDoc(i);
}

void Studio::showDoc(int i) {
    if (i < 0 || i >= docs_.size()) return;
    setCurrentIndex(i);
    if (page_ != "quick" && page_ != "graph") setPage(docs_[i]->document().contains("quick") && !docs_[i]->quickDetached() ? "quick" : "graph");
}

void Studio::closeDoc(int index) {
    if (index < 0 || index >= docs_.size()) return;
    docs_.takeAt(index)->deleteLater();
    if (current_ >= docs_.size()) current_ = docs_.size() - 1;
    emit docsChanged();
    emit currentChanged();
    saveTabs();
}

QString Studio::newScene(const QString& templ) {
    QJsonObject s{{"schemaVersion", 1}, {"id", newId()}, {"revision", 1}, {"nodes", QJsonArray()}, {"links", QJsonArray()}};
    QJsonArray nodes, links;
    auto node = [](const QString& id, const QString& type, double x, double y, const QJsonObject& data) {
        return QJsonObject{{"id", id}, {"type", type}, {"label", id}, {"position", QJsonObject{{"x", x}, {"y", y}}}, {"data", data}};
    };
    auto link = [](const QString& a, const QString& b, const QString& pin) {
        return QJsonObject{{"from", QJsonObject{{"node", a}, {"pin", "out"}}}, {"to", QJsonObject{{"node", b}, {"pin", pin}}}};
    };
    if (templ == "quick") return newQuickScene({});
    if (templ == "simple" || templ == "filters") {
        bool hw = false;
        for (const auto& e : encoders_) if (e.toMap()["name"] == "hevc_nvenc" && e.toMap()["usable"].toBool()) hw = true;
        nodes << node("vin", "input.video", 0, 0, {{"colorSpace", "bt709"}, {"colorPrimaries", "bt709"}, {"colorTransfer", "bt709"}, {"colorRange", "tv"}});
        double x = 240;
        QString prev = "vin";
        if (templ == "filters") {
            nodes << node("scale", "filter", x, 0, {{"filter", "scale"}, {"media", "video"}, {"options", QJsonObject{{"w", "-2"}, {"h", "1080"}, {"flags", "lanczos"}}}});
            links << link(prev, "scale", "in");
            prev = "scale";
            x += 240;
            nodes << node("denoise", "filter", x, 0, {{"filter", "hqdn3d"}, {"media", "video"}});
            links << link(prev, "denoise", "in");
            prev = "denoise";
            x += 240;
        }
        nodes << node("venc", "encoder", x, 0, hw ? QJsonObject{{"encoder", "hevc_nvenc"}, {"media", "video"}, {"pixelFormat", "p010le"}, {"options", QJsonObject{{"preset", "p6"}, {"rc", "vbr"}, {"cq", "20"}}}}
                                                  : QJsonObject{{"encoder", "libx264"}, {"media", "video"}, {"options", QJsonObject{{"preset", "medium"}, {"crf", "20"}}}});
        links << link(prev, "venc", "in");
        nodes << node("ain", "input.audio", 0, 180, {{"tracks", "mix"}});
        QJsonObject af{{"encoder", "aac"}, {"media", "audio"}, {"global", QJsonObject{{"bitrate", "256k"}}}};
        if (templ == "filters") {
            nodes << node("loud", "filter", 240, 180, {{"filter", "loudnorm"}, {"media", "audio"}, {"options", QJsonObject{{"I", "-14"}, {"TP", "-1"}}}});
            links << link("ain", "loud", "in");
            nodes << node("aenc", "encoder", 480, 180, af);
            links << link("loud", "aenc", "in");
        } else {
            nodes << node("aenc", "encoder", 240, 180, af);
            links << link("ain", "aenc", "in");
        }
        double mx = x + 260;
        nodes << node("mux", "muxer", mx, 90, {{"format", "mp4"}, {"options", QJsonObject{{"movflags", "+faststart"}}}, {"chapters", "markers"}});
        nodes << node("out", "output.file", mx + 240, 90, {{"filename", "{host_path}"}});
        links << link("venc", "mux", "in0") << link("aenc", "mux", "in1") << link("mux", "out", "in");
        s["nodes"] = nodes;
        s["links"] = links;
        s["name"] = templ == "filters" ? tr("New scene (with filters)") : tr("New scene");
    } else {
        s["name"] = tr("New blank scene");
    }
    QString err;
    if (!Core::instance().saveScene(s, 0, nullptr, &err)) {
        showToast(tr("Could not create the scene: %1").arg(err));
        return {};
    }
    rescan();
    openScene(s["id"].toString());
    setPage(templ == "quick" ? "quick" : "graph");
    return s["id"].toString();
}

QVariantMap Studio::previewQuick(const QVariantMap& settings) const {
    const QuickResult r = generateQuick(QuickSettings::fromJson(QJsonObject::fromVariantMap(settings)), usableEncoders());
    const SizeEstimate e = estimateSize(r.scene);
    QString video, container;
    bool cappedQuality = false;
    for (const auto& v : r.scene["nodes"].toArray()) {
        const QJsonObject n = v.toObject(), d = n["data"].toObject();
        if (n["type"] == "encoder" && d["media"] == "video") {
            video = d["encoder"].toString();
            const auto options = d["options"].toObject();
            cappedQuality = options.contains("cq") || options.contains("crf");
        }
        if (n["type"] == "muxer") container = d["format"].toString();
    }
    return {{"mbPerMinute", e.targetSizeMB > 0 ? 0.0 : e.mbPerMinute}, {"low", e.lowMbPerMinute}, {"high", e.highMbPerMinute},
            {"targetSizeMB", e.targetSizeMB}, {"cappedQuality", cappedQuality}, {"notes", r.notes}, {"video", video}, {"container", container}};
}

QString Studio::newQuickScene(const QVariantMap& settings, const QString& name, const QString& description) {
    const QuickResult r = generateQuick(QuickSettings::fromJson(QJsonObject::fromVariantMap(settings)), usableEncoders());
    const QString title = name.simplified().left(80);
    QJsonObject s{{"schemaVersion", 1}, {"id", newId()}, {"revision", 1}, {"nodes", r.scene["nodes"]}, {"links", r.scene["links"]},
                  {"quick", r.scene["quick"]}, {"name", title.isEmpty() ? tr("New scene (Quick)") : title}};
    if (!description.trimmed().isEmpty()) s["description"] = description.trimmed().left(400);
    QString err;
    if (!Core::instance().saveScene(s, 0, nullptr, &err)) {
        showToast(tr("Could not create the scene: %1").arg(err));
        return {};
    }
    rescan();
    openScene(s["id"].toString());
    if (SceneDoc* d = current(); d && d->sceneId() == s["id"].toString()) d->setQuickNotes(r.notes);
    setPage("quick");
    return s["id"].toString();
}

QString Studio::duplicateScene(const QString& id) {
    QJsonObject s = Core::instance().readScene(id);
    if (s.isEmpty()) return {};
    s["id"] = newId();
    s["name"] = tr("%1 (copy)").arg(s["name"].toString());
    s["revision"] = 1;
    s.remove("origin");
    QString err;
    if (!Core::instance().saveScene(s, 0, nullptr, &err)) {
        showToast(err);
        return {};
    }
    rescan();
    openScene(s["id"].toString());
    return s["id"].toString();
}

bool Studio::renameScene(const QString& id, const QString& name) {
    if (name.trimmed().isEmpty()) return false;
    int i = docIndex(id);
    if (i >= 0) {
        docs_[i]->setName(name);
        return docs_[i]->save();
    }
    QJsonObject s = Core::instance().readScene(id);
    if (s.isEmpty()) return false;
    s["name"] = name.trimmed();
    QString err;
    bool ok = Core::instance().saveScene(s, s["revision"].toInteger(), nullptr, &err);
    if (!ok) showToast(err);
    rescan();
    return ok;
}

bool Studio::deleteScene(const QString& id) {
    if (!Core::isSceneId(id)) return false;
    int i = docIndex(id);
    if (i >= 0) closeDoc(i);
    QString path = Core::instance().storeDir() + "/scenes/" + id + ".json";
    bool ok = QFile::moveToTrash(path);
    if (!ok) ok = QFile::remove(path);
    showToast(ok ? tr("Scene moved to the Recycle Bin.") : tr("Could not delete the scene."));
    rescan();
    return ok;
}

QString Studio::storeIdFor(const QString& fileId) {
    const QString id = fileId.trimmed().toLower();
    return Core::isSceneId(id) && id != QStringLiteral("00000000-0000-0000-0000-000000000000") ? id : QString();
}

QString Studio::importScene(const QUrl& file) {
    QFile f(file.toLocalFile());
    if (!f.open(QIODevice::ReadOnly)) {
        showToast(tr("Could not read %1").arg(file.toLocalFile()));
        return {};
    }
    QJsonObject s = QJsonDocument::fromJson(f.readAll()).object();
    if (s.isEmpty() || !s.value("nodes").isArray()) {
        showToast(tr("That file is not a Reflekt scene."));
        return {};
    }
    // Never overwrite an existing scene by importing: imported copies get a new id. So do
    // files whose id the store can't take (it must be a lowercase UUID: it becomes the file name).
    QString id = storeIdFor(s["id"].toString());
    if (id.isEmpty() || !Core::instance().readScene(id).isEmpty()) id = newId();
    s["id"] = id;
    s["revision"] = 1;
    QString err;
    if (!Core::instance().saveScene(s, 0, nullptr, &err)) {
        showToast(tr("Import failed: %1").arg(err));
        return {};
    }
    rescan();
    openScene(s["id"].toString());
    showToast(tr("Imported \"%1\".").arg(s["name"].toString()));
    return s["id"].toString();
}

bool Studio::exportScene(const QString& id, const QUrl& file) {
    int i = docIndex(id);
    QJsonObject s = i >= 0 ? docs_[i]->document() : Core::instance().readScene(id);
    const QByteArray bytes = QJsonDocument(s).toJson();
    QSaveFile f(file.toLocalFile());
    bool ok = !s.isEmpty() && f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
    showToast(ok ? tr("Exported to %1").arg(QDir::toNativeSeparators(file.toLocalFile())) : tr("Export failed."));
    return ok;
}

QJsonObject Studio::findLibraryScene(const QString& id) const {
    QDir dir(Core::instance().libraryDir());
    for (const auto& fi : dir.entryInfoList({"*.json"}, QDir::Files)) {
        QFile f(fi.filePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        QJsonObject s = QJsonDocument::fromJson(f.readAll()).object();
        if (s["id"].toString() == id) return s;
    }
    return {};
}

QString Studio::useLibraryScene(const QString& id) {
    QJsonObject s = findLibraryScene(id);
    if (s.isEmpty()) return {};
    s["origin"] = QJsonObject{{"libraryId", id}, {"libraryRevision", s["revision"].toInteger()}};
    s["id"] = newId();
    s["revision"] = 1;
    QString err;
    if (!Core::instance().saveScene(s, 0, nullptr, &err)) {
        showToast(err);
        return {};
    }
    rescan();
    openScene(s["id"].toString());
    showToast(tr("Added \"%1\" to your scenes.").arg(s["name"].toString()));
    return s["id"].toString();
}

QVariantList Studio::revisions(const QString& id) const {
    if (!Core::isSceneId(id)) return {};
    QVariantList out;
    QJsonObject cur = Core::instance().readScene(id);
    if (!cur.isEmpty())
        out << QVariantMap{{"revision", cur["revision"].toInteger()}, {"label", tr("rev %1 (current)").arg(cur["revision"].toInteger())}};
    QDir hist(Core::instance().storeDir() + "/history/" + id);
    QList<int> revs;
    for (const auto& fi : hist.entryInfoList({"*.json"}, QDir::Files)) {
        bool ok = false;
        const int r = fi.completeBaseName().toInt(&ok);
        if (ok && r > 0 && fi.completeBaseName() == QString::number(r)) revs << r;
    }
    std::sort(revs.begin(), revs.end(), std::greater<int>());
    for (int r : revs) out << QVariantMap{{"revision", r}, {"label", tr("rev %1").arg(r)}};
    return out;
}

static QJsonObject loadRevision(const QString& id, int rev) {
    if (!Core::isSceneId(id)) return {};
    QJsonObject cur = Core::instance().readScene(id);
    if (rev <= 0 || cur["revision"].toInteger() == rev) return cur;
    QFile f(Core::instance().storeDir() + "/history/" + id + "/" + QString::number(rev) + ".json");
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

QVariantList Studio::diff(const QString& aId, int aRev, const QString& bId, int bRev) const {
    QVariantList out;
    for (const auto& r : diffScenes(loadRevision(aId, aRev), loadRevision(bId, bRev)))
        out << QVariantMap{{"kind", r.kind == DiffRow::Added ? "added" : r.kind == DiffRow::Removed ? "removed" : "changed"},
                           {"path", r.path}, {"before", r.before}, {"after", r.after}};
    return out;
}

QVariantList Studio::lookupOptions(const QString& section, QHash<QString, QJsonArray>& rawCache,
                                   QHash<QString, QVariantList>& varCache, const QString& name) const {
    if (name.isEmpty()) return {};
    if (auto it = varCache.constFind(name); it != varCache.constEnd()) return *it;
    if (!rawIndexed_) {
        rawIndexed_ = true;
        const QJsonObject caps = Core::instance().capabilities();
        auto indexRaw = [](const QJsonArray& arr, QHash<QString, QJsonArray>& dst) {
            dst.reserve(arr.size());
            for (const auto& v : arr) {
                const QJsonObject o = v.toObject();
                const QString n = o["name"].toString();
                if (!n.isEmpty()) dst.insert(n, o["options"].toArray());
            }
        };
        indexRaw(caps["encoders"].toArray(), rawEncOpts_);
        indexRaw(caps["filters"].toArray(), rawFltOpts_);
        indexRaw(caps["muxers"].toArray(), rawMuxOpts_);
    }
    (void)section;
    const QVariantList list = rawCache.value(name).toVariantList();
    varCache.insert(name, list);
    return list;
}

QVariantMap Studio::encoderInfo(const QString& name) const { return encoderInfoMap_.value(name); }
QVariantList Studio::encoderOptions(const QString& name) const { return lookupOptions("encoders", rawEncOpts_, encoderOpts_, name); }
QVariantList Studio::filterOptions(const QString& name) const { return lookupOptions("filters", rawFltOpts_, filterOpts_, name); }
QVariantList Studio::muxerOptions(const QString& name) const { return lookupOptions("muxers", rawMuxOpts_, muxerOpts_, name); }

QVariantMap Studio::ffmpeg() const { return ffmpeg_; }
QVariantMap Studio::system() const { return system_; }

QStringList Studio::hardwareSummary() const { return hardwareSummary_; }

// ---- settings ----
QString Studio::theme() const { return QSettings().value("theme", "system").toString(); }
void Studio::setTheme(const QString& t) { QSettings().setValue("theme", t); emit settingsChanged(); }
QString Studio::language() const { return QSettings().value("language", "en").toString(); }
void Studio::setLanguage(const QString& l) {
    if (l == language()) return;
    QSettings().setValue("language", l);
    emit settingsChanged();
    emit languageChangeRequested(l);
}
int Studio::logLevel() const { return QSettings().value("logLevel", int(RK_LOG_INFO)).toInt(); }
void Studio::setLogLevel(int l) { QSettings().setValue("logLevel", l); emit settingsChanged(); }
bool Studio::logToFile() const { return QSettings().value("logToFile", true).toBool(); }
void Studio::setLogToFile(bool b) { QSettings().setValue("logToFile", b); emit settingsChanged(); }
int Studio::logRetentionDays() const { return QSettings().value("logRetentionDays", 14).toInt(); }
void Studio::setLogRetentionDays(int d) { QSettings().setValue("logRetentionDays", d); emit settingsChanged(); }
QString Studio::ffmpegDir() const { return QSettings().value("ffmpegDir").toString(); }
void Studio::setFfmpegDir(const QString& d) { QSettings().setValue("ffmpegDir", d); emit settingsChanged(); }
void Studio::setMicaActive(bool m) { mica_ = m; emit settingsChanged(); }

// ---- misc ----
void Studio::copyText(const QString& text) {
    QGuiApplication::clipboard()->setText(text);
    showToast(tr("Copied to the clipboard."));
}
void Studio::openLogFolder() { openFolder(Core::instance().logDir()); }
void Studio::openFolder(const QString& path) {
    QDir().mkpath(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
void Studio::revealFile(const QString& path) const {
    if (path.isEmpty()) return;
    QFileInfo fi(path);
    if (fi.exists()) QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(fi.absoluteFilePath())});
    else QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
}
QString Studio::urlToLocalPath(const QUrl& url) const { return url.toLocalFile(); }
void Studio::showToast(const QString& text) {
    toast_ = text;
    emit toastChanged();
    toastTimer_.start();
}
QString Studio::quickPlatformName(const QString& id) const { return studio::quickPlatformName(id); }
QStringList Studio::quickPlatforms() const { return studio::quickPlatforms(); }

void Studio::saveTabs() const {
    QStringList ids;
    for (auto* d : docs_) ids << d->sceneId();
    QSettings s;
    s.setValue("openTabs", ids);
    s.setValue("currentTab", current_);
}

void Studio::restoreTabs() {
    QSettings s;
    const QStringList ids = s.value("openTabs").toStringList();
    int cur = s.value("currentTab", 0).toInt();
    for (const auto& id : ids) if (!Core::instance().readScene(id).isEmpty()) openScene(id);
    if (!docs_.isEmpty()) setCurrentIndex(std::clamp(cur, 0, int(docs_.size()) - 1));
}

}  // namespace studio
