#include "Core.h"

#include <reflekt/product_config.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QSettings>

namespace studio {

Core& Core::instance() {
    static Core c;
    return c;
}

Core::Core() {
    QSettings s;
    rk_context_desc d{};
    d.struct_size = sizeof d;
    d.abi_version = RK_ABI_VERSION;
    // Studio or Transcode: the log file and lines are named after the app.
    static const QByteArray hostName = QCoreApplication::applicationName().isEmpty()
        ? QByteArray(REFLEKT_EDITOR_NAME) : QCoreApplication::applicationName().toUtf8();
    d.host_name = hostName.constData();
    QByteArray ffdir = s.value("ffmpegDir").toString().toUtf8();
    d.ffmpeg_dir = ffdir.isEmpty() ? nullptr : ffdir.constData();
    QByteArray store = qEnvironmentVariable("REFLEKT_STORE_DIR").toUtf8();
    d.store_dir = store.isEmpty() ? nullptr : store.constData();
    d.log_fn = &Core::onLog;
    d.log_user = this;
    d.log_level = static_cast<rk_log_level>(s.value("logLevel", int(RK_LOG_INFO)).toInt());
    d.log_to_file = s.value("logToFile", true).toBool() ? 1 : 0;
    d.log_retention_days = s.value("logRetentionDays", 14).toInt();
    rk_context* ctx = nullptr;
    if (rk_context_create(&d, &ctx) != RK_OK) {
        error_ = ctx ? QString::fromUtf8(rk_context_last_error(ctx)) : QStringLiteral("The Reflekt core could not start.");
        rk_context_destroy(ctx);
        return;
    }
    ctx_ = ctx;
}

void RK_CALL Core::onLog(void* user, rk_log_level level, rk_phase phase, const char* msg) {
    auto* self = static_cast<Core*>(user);
    std::lock_guard lk(self->sinkMu_);
    if (self->sink_) self->sink_(int(level), int(phase), QString::fromUtf8(msg));
}

void Core::setSink(Sink s) {
    std::lock_guard lk(sinkMu_);
    sink_ = std::move(s);
}

static QJsonObject parseObject(const char* text) {
    return QJsonDocument::fromJson(QByteArray(text)).object();
}

QJsonObject Core::capabilities() {
    if (!ctx_) return {};
    if (caps_.isEmpty()) caps_ = parseObject(rk_context_capabilities_json(ctx_, 0));
    return caps_;
}

QJsonObject Core::systemInfo() { return ctx_ ? parseObject(rk_context_system_info_json(ctx_)) : QJsonObject{}; }

QString Core::storeDir() { return ctx_ ? QString::fromUtf8(rk_store_dir(ctx_)) : QString(); }

QString Core::logDir() { return QDir(storeDir()).filePath("logs"); }

QString Core::libraryDir() {
    QDir installed(QCoreApplication::applicationDirPath());
    if (installed.cdUp() && installed.exists("library")) return installed.filePath("library");
    return QStringLiteral(REFLEKT_SOURCE_LIBRARY);
}

QJsonArray Core::listScenes() {
    if (!ctx_) return {};
    return QJsonDocument::fromJson(QByteArray(rk_store_list_json(ctx_))).array();
}

bool Core::isSceneId(const QString& id) {
    // Store and history paths use the same canonical UUIDs as core/src/store.cpp.
    static const QRegularExpression uuid(R"(\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\z)");
    return uuid.match(id).hasMatch();
}

QJsonObject Core::readScene(const QString& id) {
    if (!isSceneId(id)) return {};
    QFile f(QDir(storeDir()).filePath("scenes/" + id + ".json"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

bool Core::saveScene(const QJsonObject& scene, qint64 expectedRevision, qint64* outRevision, QString* err) {
    if (!ctx_) {
        if (err) *err = error_;
        return false;
    }
    QByteArray text = QJsonDocument(scene).toJson(QJsonDocument::Compact);
    int64_t rev = 0;
    if (rk_store_save_scene_json(ctx_, text.constData(), expectedRevision, &rev) != RK_OK) {
        if (err) *err = QString::fromUtf8(rk_context_last_error(ctx_));
        return false;
    }
    if (outRevision) *outRevision = rev;
    return true;
}

bool Core::isCommandTrusted(const QString& command, const QString& workingDir) {
    return ctx_ && rk_store_is_command_trusted(ctx_, command.toUtf8().constData(), workingDir.toUtf8().constData()) == 1;
}

bool Core::setCommandTrusted(const QString& command, const QString& workingDir, bool trusted) {
    return ctx_ && rk_store_set_command_trusted(ctx_, command.toUtf8().constData(), workingDir.toUtf8().constData(), trusted ? 1 : 0) == RK_OK;
}

bool Core::isDestinationTrusted(const QString& kind, const QString& value) {
    return ctx_ && rk_store_is_destination_trusted(ctx_, kind.toUtf8().constData(), value.toUtf8().constData()) == 1;
}

bool Core::setDestinationTrusted(const QString& kind, const QString& value, bool trusted) {
    return ctx_ && rk_store_set_destination_trusted(ctx_, kind.toUtf8().constData(), value.toUtf8().constData(), trusted ? 1 : 0) == RK_OK;
}

int Core::syncLibrary() {
    if (!ctx_) return 0;
    return rk_store_sync_library(ctx_, QDir::toNativeSeparators(libraryDir()).toUtf8().constData());
}

Validation Core::validate(const QJsonObject& scene) {
    Validation v;
    if (!ctx_) {
        v.parseError = error_;
        return v;
    }
    QByteArray text = QJsonDocument(scene).toJson(QJsonDocument::Compact);
    rk_scene* sc = nullptr;
    if (rk_scene_load_json(ctx_, text.constData(), &sc) != RK_OK) {
        v.parseError = QString::fromUtf8(rk_context_last_error(ctx_));
        return v;
    }
    v.parsed = true;
    v.findings = QJsonDocument::fromJson(QByteArray(rk_scene_validate_json(sc, nullptr, nullptr))).array();
    v.summary = QString::fromUtf8(rk_scene_summary(sc));
    v.extension = QString::fromUtf8(rk_scene_primary_extension(sc));
    v.hints = parseObject(rk_scene_host_hints_json(sc));
    rk_scene_destroy(sc);
    return v;
}

}  // namespace studio
