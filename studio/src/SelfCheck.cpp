#include "SelfCheck.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace studio {

SelfCheck::SelfCheck(QObject* parent) : QObject(parent) {
    program_ = QDir(QCoreApplication::applicationDirPath()).filePath("reflekt-cli.exe");
    proc_.setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    // A console program started from a window: no black console window on top.
    proc_.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    connect(&proc_, &QProcess::readyReadStandardOutput, this, [this] {
        pending_ += proc_.readAllStandardOutput();
        for (qsizetype nl; (nl = pending_.indexOf('\n')) >= 0;) {
            const QByteArray line = pending_.left(nl).trimmed();
            pending_.remove(0, nl + 1);
            if (!line.isEmpty()) feedLine(line);
        }
    });
    // Warnings also go to the log file, which the zip carries; nothing to show here.
    connect(&proc_, &QProcess::readyReadStandardError, this, [this] { proc_.readAllStandardError(); });
    connect(&proc_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        killTimer_.stop();
        if (!pending_.trimmed().isEmpty()) feedLine(pending_.trimmed());
        pending_.clear();
        ended(code, st == QProcess::CrashExit);
    });
    connect(&proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        error_ = tr("The self-test program (reflekt-cli.exe) didn't start. Reinstalling Reflekt puts it back.");
        state_ = "error";
        emit changed();
        emit finished();
    });
    // Stop asks the program to finish the check under way and save the results; if it
    // doesn't end in time, it's ended without a zip.
    killTimer_.setSingleShot(true);
    killTimer_.setInterval(60000);
    connect(&killTimer_, &QTimer::timeout, this, [this] { proc_.kill(); });
}

SelfCheck::~SelfCheck() {
    if (proc_.state() != QProcess::NotRunning) {
        proc_.kill();
        proc_.waitForFinished(3000);
    }
}

QString SelfCheck::zipName() const { return zipPath_.isEmpty() ? QString() : QFileInfo(zipPath_).fileName(); }

void SelfCheck::reset() {
    results_.clear();
    total_ = passed_ = failed_ = skipped_ = seconds_ = 0;
    current_.clear();
    zipPath_.clear();
    error_.clear();
    stopped_ = sawDone_ = false;
    pending_.clear();
}

void SelfCheck::run() {
    if (running()) return;
    reset();
    state_ = "running";
    emit changed();
    QStringList args = {"self-test", "--progress-json"};
    if (quick_) args << "--quick";
    proc_.start(program_, args);
}

void SelfCheck::stop() {
    if (state_ != "running") return;
    state_ = "stopping";
    emit changed();
    proc_.write("stop\n");
    killTimer_.start();
}

void SelfCheck::showZip() const {
    if (zipPath_.isEmpty()) return;
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(zipPath_)});
}

void SelfCheck::feedLine(const QByteArray& line) {
    const QJsonObject e = QJsonDocument::fromJson(line).object();
    const QString ev = e.value("event").toString();
    if (ev == "plan") {
        total_ = e.value("checks").toArray().size();
    } else if (ev == "start") {
        current_ = e.value("name").toString();
    } else if (ev == "result") {
        const QString st = e.value("status").toString();
        (st == "pass" ? passed_ : st == "fail" ? failed_ : skipped_)++;
        results_.append(e.toVariantMap());
        current_.clear();
    } else if (ev == "done") {
        sawDone_ = true;
        zipPath_ = e.value("zip").toString();
        error_ = e.value("error").toString();
        stopped_ = e.value("stopped").toBool();
        seconds_ = e.value("seconds").toInt();
    } else if (ev == "error") {
        error_ = e.value("message").toString();
    } else {
        return;  // not one of ours
    }
    emit changed();
}

void SelfCheck::ended(int code, bool crashed) {
    current_.clear();
    if (!sawDone_ && error_.isEmpty())
        error_ = state_ == "stopping" ? tr("The self-test was stopped before it could save its results.")
               : crashed            ? tr("The self-test closed unexpectedly. Its log is in Reflekt's log folder.")
                                    : tr("The self-test ended without results (exit code %1).").arg(code);
    state_ = zipPath_.isEmpty() ? "error" : "done";
    emit changed();
    emit finished();
}

void SelfCheck::preview(const QString& which) {
    reset();
    state_ = "running";
    const char* lines[] = {
        R"j({"event":"plan","checks":[{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}]})j",
        R"j({"event":"result","id":"gpu-h264_nvenc","group":"Graphics card encoders","name":"H.264 on NVIDIA (NVENC)","status":"pass","seconds":1.4,"detail":"h264 1920x1080 59.940 fps, 120 frames"})j",
        R"j({"event":"result","id":"gpu-h264_amf","group":"Graphics card encoders","name":"H.264 on AMD (AMF)","status":"skipped","seconds":0,"detail":"not usable on this PC: no AMD graphics card"})j",
        R"j({"event":"result","id":"gpu-av1_nvenc","group":"Graphics card encoders","name":"AV1 on NVIDIA (NVENC)","status":"fail","seconds":0.8,"detail":"the export failed: the driver is older than this encoder needs"})j",
        R"j({"event":"result","id":"cpu-x264","group":"Processor encoders","name":"H.264 (x264)","status":"pass","seconds":0.9,"detail":"h264 1920x1080 59.940 fps, 120 frames"})j",
        R"j({"event":"start","id":"cpu-x265","name":"HEVC 10-bit (x265)"})j",
    };
    for (const char* l : lines) feedLine(l);
    if (which == "done") {
        feedLine(R"j({"event":"result","id":"cpu-x265","group":"Processor encoders","name":"HEVC 10-bit (x265)","status":"pass","seconds":2.8,"detail":"hevc 1920x1080 59.940 fps, 120 frames"})j");
        sawDone_ = true;
        zipPath_ = "C:/Users/Tester/Desktop/Reflekt self-test 0.3.3 2026-12-14 1540.zip";
        state_ = "done";
    }
    emit changed();
}

}  // namespace studio
