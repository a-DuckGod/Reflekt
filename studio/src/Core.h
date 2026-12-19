// Process-wide access to reflekt_core for Reflekt Studio.
#pragma once

#include <reflekt/reflekt.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <mutex>

namespace studio {

struct Validation {
    bool parsed = false;
    QString parseError;
    QJsonArray findings;
    QString summary;
    QString extension;
    QJsonObject hints;
};

class Core {
public:
    static Core& instance();

    bool ok() const { return ctx_ != nullptr; }
    QString error() const { return error_; }
    rk_context* ctx() const { return ctx_; }

    QJsonObject capabilities();  // cached; encoders/filters/muxers with options + HW probe
    QJsonObject systemInfo();
    QString storeDir();
    QString logDir();
    QString libraryDir();  // installed <bin>\..\library, else the source tree's library/

    QJsonArray listScenes();
    static bool isSceneId(const QString& id);
    QJsonObject readScene(const QString& id);  // {} if missing
    bool saveScene(const QJsonObject& scene, qint64 expectedRevision, qint64* outRevision, QString* err);
    int syncLibrary();
    bool isCommandTrusted(const QString& command, const QString& workingDir);
    bool setCommandTrusted(const QString& command, const QString& workingDir, bool trusted);
    bool isDestinationTrusted(const QString& kind, const QString& value);  // see rk_store_is_destination_trusted
    bool setDestinationTrusted(const QString& kind, const QString& value, bool trusted);
    Validation validate(const QJsonObject& scene);

    // Receives every core log line (any thread). One sink at a time.
    using Sink = std::function<void(int level, int phase, const QString& text)>;
    void setSink(Sink s);

private:
    Core();
    static void RK_CALL onLog(void* user, rk_log_level level, rk_phase phase, const char* msg);
    rk_context* ctx_ = nullptr;
    QString error_;
    QJsonObject caps_;
    std::mutex sinkMu_;
    Sink sink_;
};

}  // namespace studio
