#include "SceneTest.h"

#include "Core.h"
#include "synth.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QMetaObject>
#include <QStandardPaths>
#include <QtConcurrent>

#include <chrono>

namespace studio {

namespace {
const char* kPhaseNames[] = {"PRE-INIT", "INIT", "PRE-OPEN", "OPEN", "ENCODE", "PRE-CLOSE", "CLOSE"};
const char* kLevelNames[] = {"ERROR", "WARN", "INFO", "DEBUG", "TRACE"};

int rangeValue(const QString& s) { return s == "tv" ? 1 : s == "pc" ? 2 : 0; }
int spaceValue(const QString& s) { return s == "bt709" ? 1 : s == "bt2020nc" ? 9 : 0; }
int primValue(const QString& s) { return s == "bt709" ? 1 : s == "bt2020nc" ? 9 : 0; }
int trcValue(const QString& s) { return s == "bt709" ? 1 : s == "smpte2084" ? 16 : s == "arib-std-b67" ? 18 : 0; }
rk_pixel_format pixValue(const QString& s) {
    if (s == "bgra16") return RK_PIX_BGRA16;
    if (s == "bgra32f") return RK_PIX_BGRA32F;
    if (s == "vuya8") return RK_PIX_VUYA8;
    if (s == "yuv420p") return RK_PIX_YUV420P8;
    if (s == "yuv420p10") return RK_PIX_YUV420P10;
    if (s == "p010") return RK_PIX_P010;
    return RK_PIX_BGRA8;
}
}  // namespace

SceneTest::SceneTest(QObject* parent) : QObject(parent) {
    logTimer_.setSingleShot(true);
    logTimer_.setInterval(40);
    connect(&logTimer_, &QTimer::timeout, this, &SceneTest::flushLog);
}

void SceneTest::flushLog() {
    if (!logPending_) return;
    logPending_ = false;
    emit logChanged();
}

void SceneTest::append(int level, int phase, const QString& text) {
    log_.append(QVariantMap{{"level", kLevelNames[std::clamp(level, 0, 4)]}, {"phase", kPhaseNames[std::clamp(phase, 0, 6)]},
                            {"text", text}, {"time", QTime::currentTime().toString("HH:mm:ss.zzz")}});
    logPending_ = true;
    if (!logTimer_.isActive()) logTimer_.start();
}

void SceneTest::clearLog() {
    logTimer_.stop();
    logPending_ = false;
    log_.clear();
    emit logChanged();
}

QString SceneTest::logText() const {
    QStringList lines;
    for (const auto& v : log_) {
        QVariantMap m = v.toMap();
        lines << QString("%1 %2 %3 %4").arg(m["time"].toString(), m["level"].toString().leftJustified(5), m["phase"].toString().leftJustified(9), m["text"].toString());
    }
    if (!filtergraph_.isEmpty()) lines << "" << "filtergraph:" << filtergraph_;
    if (!result_.isEmpty()) lines << "" << result_;
    return lines.join('\n');
}

SceneTest::~SceneTest() {
    // Join the worker before members go away; its queued callbacks die with this object.
    cancel_ = true;
    future_.waitForFinished();
    Core::instance().setSink(nullptr);
}

void SceneTest::runJson(const QString& sceneJson) { run(QJsonDocument::fromJson(sceneJson.toUtf8()).object()); }

void SceneTest::run(const QJsonObject& scene) {
    if (running_) return;
    running_ = true;
    success_ = false;
    cancel_ = false;
    result_.clear();
    filtergraph_.clear();
    fps_ = 0;
    framesDone_ = 0;
    clearLog();
    QString out;
    if (!nullOutput_) {
        QDir dir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
        dir.mkpath("Reflekt Scene Test");
        out = dir.filePath("Reflekt Scene Test/" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".out");
    }
    outputPath_ = out;
    emit stateChanged();

    Core::instance().setSink([this](int level, int phase, const QString& text) {
        QMetaObject::invokeMethod(this, [this, level, phase, text] { append(level, phase, text); }, Qt::QueuedConnection);
    });
    QByteArray json = QJsonDocument(scene).toJson(QJsonDocument::Compact);
    const Config cfg{width_, height_, fpsNum_, fpsDen_, pixelFormat_, fieldOrder_, colorRange_, colorSpace_,
                     transfer_, audioLayout_, audioTracks_, sampleRate_, frames_};
    future_ = QtConcurrent::run([this, json, out, cfg] { work(json, out, cfg); });
}

void SceneTest::work(const QByteArray& sceneJson, const QString& outPath, const Config& cfg) {
    using clock = std::chrono::steady_clock;
    Core& core = Core::instance();
    auto finish = [this](bool ok, const QString& text, const QString& graph, const QString& path) {
        QMetaObject::invokeMethod(this, [=, this] {
            Core::instance().setSink(nullptr);
            logTimer_.stop();
            flushLog();
            running_ = false;
            success_ = ok;
            result_ = text;
            if (!graph.isEmpty()) filtergraph_ = graph;
            outputPath_ = path;
            emit stateChanged();
            emit finished();
        }, Qt::QueuedConnection);
    };
    if (!core.ok()) return finish(false, core.error(), {}, {});

    rk_scene* sc = nullptr;
    if (rk_scene_load_json(core.ctx(), sceneJson.constData(), &sc) != RK_OK)
        return finish(false, QString::fromUtf8(rk_context_last_error(core.ctx())), {}, {});

    const int fpsNum = std::max(1, cfg.fpsNum);
    const int fpsDen = std::max(1, cfg.fpsDen);
    const int sampleRate = std::max(1, cfg.sampleRate);
    const int frames = std::max(0, cfg.frames);

    rk_stream_info vi{};
    vi.struct_size = sizeof vi;
    vi.width = cfg.width;
    vi.height = cfg.height;
    vi.par_num = vi.par_den = 1;
    vi.fps_num = fpsNum;
    vi.fps_den = fpsDen;
    vi.timebase_num = fpsDen;
    vi.timebase_den = fpsNum;
    vi.field_order = cfg.fieldOrder == "tff" ? RK_FIELD_TFF : cfg.fieldOrder == "bff" ? RK_FIELD_BFF : RK_FIELD_PROGRESSIVE;
    vi.pixel_format = pixValue(cfg.pixelFormat);
    vi.color_range = rangeValue(cfg.colorRange);
    vi.color_space = spaceValue(cfg.colorSpace);
    vi.color_primaries = primValue(cfg.colorSpace);
    vi.color_transfer = trcValue(cfg.transfer);
    vi.total_frames = frames;

    const int ch = cfg.audioLayout == "none" ? 0 : cfg.audioLayout == "mono" ? 1 : cfg.audioLayout.startsWith("5.1") ? 6 : 2;
    QByteArray layout = cfg.audioLayout.toUtf8();
    std::vector<rk_audio_info> ai;
    for (int t = 0; ch && t < std::max(1, cfg.audioTracks); ++t)
        ai.push_back({sizeof(rk_audio_info), sampleRate, ch, layout.constData(), 1, cfg.audioTracks > 1 ? t : -1});

    QString path = outPath;
    if (!path.isEmpty()) {
        const QString ext = QString::fromUtf8(rk_scene_primary_extension(sc));
        path.chop(4);
        path += "." + (ext.isEmpty() ? QStringLiteral("mkv") : ext);
    }
    QByteArray pathUtf8 = path.toUtf8();
    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = sc;
    d.host_output_path = pathUtf8.constData();
    d.video = &vi;
    d.audio = ai.data();
    d.audio_count = uint32_t(ai.size());
    d.flags = outPath.isEmpty() ? RK_EXPORT_NULL_OUTPUT : 0;

    rk_export* ex = nullptr;
    rk_result r = rk_export_begin(core.ctx(), &d, &ex);
    if (r != RK_OK) {
        QString err = QString::fromUtf8(ex ? rk_export_last_error(ex) : rk_context_last_error(core.ctx()));
        rk_export_destroy(ex);
        rk_scene_destroy(sc);
        return finish(false, tr("Could not start: %1").arg(err), {}, {});
    }
    QString graph = QString::fromUtf8(rk_export_filtergraph_description(ex));
    QMetaObject::invokeMethod(this, [this, graph] { filtergraph_ = graph; emit stateChanged(); }, Qt::QueuedConnection);

    synth::VideoBuffer vb;
    rk_video_frame vf;
    std::vector<std::vector<float>> planes;
    std::vector<const float*> ptrs;
    int64_t sent = 0;
    auto t0 = clock::now();
    auto lastUi = t0;
    for (int n = 0; n < frames && r == RK_OK; ++n) {
        if (cancel_) {
            rk_export_cancel(ex);
            break;
        }
        synth::make_video_frame(vi, n, vb, vf);
        r = rk_export_push_video(ex, &vf);
        int64_t target = int64_t(n + 1) * sampleRate * fpsDen / fpsNum;
        while (r == RK_OK && ch && sent < target) {
            int cnt = int(std::min<int64_t>(1024, target - sent));
            synth::make_audio(ch, sampleRate, sent, cnt, planes);
            ptrs.clear();
            for (auto& p : planes) ptrs.push_back(p.data());
            for (uint32_t t = 0; t < ai.size() && r == RK_OK; ++t) r = rk_export_push_audio(ex, t, ptrs.data(), cnt);
            sent += cnt;
        }
        if (clock::now() - lastUi > std::chrono::milliseconds(200)) {
            lastUi = clock::now();
            rk_progress p{sizeof p};
            rk_export_get_progress(ex, &p);
            QMetaObject::invokeMethod(this, [this, p] {
                framesDone_ = int(p.frames_encoded);
                fps_ = p.encode_fps;
                emit progressChanged();
            }, Qt::QueuedConnection);
        }
    }
    rk_result fr = rk_export_finish(ex);
    rk_progress p{sizeof p};
    rk_export_get_progress(ex, &p);
    double secs = std::chrono::duration<double>(clock::now() - t0).count();
    QString text;
    bool ok = fr == RK_OK && r == RK_OK;
    if (ok) text = tr("Done: %1 frames in %2 s, %3 fps").arg(p.frames_encoded).arg(secs, 0, 'f', 2).arg(p.encode_fps, 0, 'f', 1);
    else if (fr == RK_E_CANCELLED || cancel_) text = tr("Cancelled after %1 frames").arg(p.frames_encoded);
    else text = tr("Failed: %1").arg(QString::fromUtf8(rk_export_last_error(ex)));
    QMetaObject::invokeMethod(this, [this, p] {
        framesDone_ = int(p.frames_encoded);
        fps_ = p.encode_fps;
        emit progressChanged();
    }, Qt::QueuedConnection);
    rk_export_destroy(ex);
    rk_scene_destroy(sc);
    finish(ok, text, graph, ok ? path : QString());
}

}  // namespace studio
