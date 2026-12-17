// The tester self-test behind Studio's Self-test page: runs `reflekt-cli self-test
// --progress-json` next to ReflektStudio.exe and follows its one-JSON-object-per-line output.
// (Studio's own --self-test flag is something else: the screenshot run of every page.)
#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantList>

namespace studio {

class SelfCheck : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)  // idle running stopping done error
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(int total READ total NOTIFY changed)
    Q_PROPERTY(int done READ done NOTIFY changed)
    Q_PROPERTY(int passed READ passed NOTIFY changed)
    Q_PROPERTY(int failed READ failed NOTIFY changed)
    Q_PROPERTY(int skipped READ skipped NOTIFY changed)
    Q_PROPERTY(QString current READ current NOTIFY changed)       // the check under way
    Q_PROPERTY(QVariantList results READ results NOTIFY changed)  // [{id,group,name,status,seconds,detail}]
    Q_PROPERTY(QString zipPath READ zipPath NOTIFY changed)
    Q_PROPERTY(QString zipName READ zipName NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool stoppedEarly READ stoppedEarly NOTIFY changed)
    Q_PROPERTY(int seconds READ seconds NOTIFY changed)
    Q_PROPERTY(bool quick MEMBER quick_ NOTIFY quickChanged)

public:
    explicit SelfCheck(QObject* parent = nullptr);
    ~SelfCheck() override;

    QString state() const { return state_; }
    bool running() const { return state_ == "running" || state_ == "stopping"; }
    int total() const { return total_; }
    int done() const { return results_.size(); }
    int passed() const { return passed_; }
    int failed() const { return failed_; }
    int skipped() const { return skipped_; }
    QString current() const { return current_; }
    QVariantList results() const { return results_; }
    QString zipPath() const { return zipPath_; }
    QString zipName() const;
    QString error() const { return error_; }
    bool stoppedEarly() const { return stopped_; }
    int seconds() const { return seconds_; }

    Q_INVOKABLE void run();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void showZip() const;  // File Explorer with the zip selected

    // The program to run; tests point it elsewhere. Default: reflekt-cli.exe beside Studio.
    void setProgram(const QString& p) { program_ = p; }
    // One line of the program's output (public for the tests).
    void feedLine(const QByteArray& line);
    // The program ended; `code` is its exit code.
    void ended(int code, bool crashed);
    // A canned run for Studio's screenshot run: "running" or "done", no program started.
    void preview(const QString& which);

signals:
    void changed();
    void quickChanged();
    void finished();

private:
    void reset();

    QProcess proc_;
    QTimer killTimer_;
    QByteArray pending_;
    QString program_;
    QString state_ = "idle", current_, zipPath_, error_;
    QVariantList results_;
    int total_ = 0, passed_ = 0, failed_ = 0, skipped_ = 0, seconds_ = 0;
    bool quick_ = false, stopped_ = false, sawDone_ = false;
};

}  // namespace studio
