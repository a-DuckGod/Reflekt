// Scene Test: runs the real engine on a scene with synthetic video/audio, on a
// worker thread, streaming the phase-tagged log back to the UI.
#pragma once

#include <QFuture>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>

#include <atomic>

namespace studio {

class SceneTest : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(QVariantList log READ log NOTIFY logChanged)
    Q_PROPERTY(QString result READ result NOTIFY stateChanged)
    Q_PROPERTY(bool success READ success NOTIFY stateChanged)
    Q_PROPERTY(double fps READ fps NOTIFY progressChanged)
    Q_PROPERTY(int framesDone READ framesDone NOTIFY progressChanged)
    Q_PROPERTY(QString filtergraph READ filtergraph NOTIFY stateChanged)
    Q_PROPERTY(QString outputPath READ outputPath NOTIFY stateChanged)

    // configuration (bound from the form)
    Q_PROPERTY(int width MEMBER width_ NOTIFY configChanged)
    Q_PROPERTY(int height MEMBER height_ NOTIFY configChanged)
    Q_PROPERTY(int fpsNum MEMBER fpsNum_ NOTIFY configChanged)
    Q_PROPERTY(int fpsDen MEMBER fpsDen_ NOTIFY configChanged)
    Q_PROPERTY(QString pixelFormat MEMBER pixelFormat_ NOTIFY configChanged)  // bgra8 bgra16 bgra32f vuya8 yuv420p yuv420p10 p010
    Q_PROPERTY(QString fieldOrder MEMBER fieldOrder_ NOTIFY configChanged)    // progressive tff bff
    Q_PROPERTY(QString colorRange MEMBER colorRange_ NOTIFY configChanged)    // auto tv pc
    Q_PROPERTY(QString colorSpace MEMBER colorSpace_ NOTIFY configChanged)    // auto bt709 bt2020nc
    Q_PROPERTY(QString transfer MEMBER transfer_ NOTIFY configChanged)        // auto bt709 smpte2084 arib-std-b67
    Q_PROPERTY(QString audioLayout MEMBER audioLayout_ NOTIFY configChanged)  // none mono stereo 5.1
    Q_PROPERTY(int audioTracks MEMBER audioTracks_ NOTIFY configChanged)
    Q_PROPERTY(int sampleRate MEMBER sampleRate_ NOTIFY configChanged)
    Q_PROPERTY(int frames MEMBER frames_ NOTIFY configChanged)
    Q_PROPERTY(bool nullOutput MEMBER nullOutput_ NOTIFY configChanged)

public:
    explicit SceneTest(QObject* parent = nullptr);
    ~SceneTest() override;
    bool running() const { return running_; }
    QVariantList log() const { return log_; }
    QString result() const { return result_; }
    bool success() const { return success_; }
    double fps() const { return fps_; }
    int framesDone() const { return framesDone_; }
    QString filtergraph() const { return filtergraph_; }
    QString outputPath() const { return outputPath_; }

    Q_INVOKABLE void run(const QJsonObject& scene);
    Q_INVOKABLE void runJson(const QString& sceneJson);
    Q_INVOKABLE void cancel() { cancel_ = true; }
    Q_INVOKABLE QString logText() const;
    Q_INVOKABLE void clearLog();

signals:
    void stateChanged();
    void logChanged();
    void progressChanged();
    void configChanged();
    void finished();

private:
    void append(int level, int phase, const QString& text);
    void flushLog();

    QTimer logTimer_;
    bool logPending_ = false;
    struct Config {
        int width = 1920, height = 1080, fpsNum = 60000, fpsDen = 1001;
        QString pixelFormat, fieldOrder, colorRange, colorSpace, transfer;
        QString audioLayout;
        int audioTracks = 1, sampleRate = 48000, frames = 300;
    };
    void work(const QByteArray& sceneJson, const QString& outPath, const Config& cfg);

    bool running_ = false, success_ = false;
    std::atomic<bool> cancel_{false};
    QFuture<void> future_;
    QVariantList log_;
    QString result_, filtergraph_, outputPath_;
    double fps_ = 0;
    int framesDone_ = 0;

    int width_ = 1920, height_ = 1080, fpsNum_ = 60000, fpsDen_ = 1001;
    QString pixelFormat_ = "bgra8", fieldOrder_ = "progressive", colorRange_ = "auto", colorSpace_ = "auto", transfer_ = "auto";
    QString audioLayout_ = "stereo";
    int audioTracks_ = 1, sampleRate_ = 48000, frames_ = 300;
    bool nullOutput_ = true;
};

}  // namespace studio
