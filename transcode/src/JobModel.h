// The Transcode queue as a list model: one row per source file.
#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QString>

namespace transcode {

struct Job {
    enum State { Probing, Pending, Running, Done, Failed, Cancelled };
    int id = 0;
    QString source;
    QString sceneId;
    QString origin;        // "" = added by hand, else the watch folder it came from
    QString info;          // one-line media summary from the probe
    double durationSec = 0;
    State state = Probing;
    QString output;        // decided when the job starts
    double progress = 0;   // 0..1
    double fps = 0;
    qint64 frames = 0, bytes = 0;
    int pass = 1, passes = 1;  // a size limit with x264/x265 encodes twice
    bool gpuDecode = false;    // the video decodes on the GPU
    QString error;
    QDateTime started, finished;
};

class JobModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countsChanged)
    Q_PROPERTY(int probing READ probing NOTIFY countsChanged)
    Q_PROPERTY(int pending READ pending NOTIFY countsChanged)
    Q_PROPERTY(int running READ running NOTIFY countsChanged)
    Q_PROPERTY(int done READ done NOTIFY countsChanged)
    Q_PROPERTY(int failed READ failed NOTIFY countsChanged)
    Q_PROPERTY(int cancelled READ cancelled NOTIFY countsChanged)

public:
    enum Role {
        IdRole = Qt::UserRole + 1, SourceRole, FileNameRole, SceneIdRole, OriginRole, InfoRole, DurationRole, StateRole,
        StateNameRole, OutputRole, ProgressRole, FpsRole, FramesRole, BytesRole, ErrorRole, EtaRole, PassRole, PassesRole, GpuDecodeRole
    };
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex& = {}) const override { return int(jobs_.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int add(const Job& j);           // returns the new id
    Job* find(int id);
    const QList<Job>& jobs() const { return jobs_; }
    void changed(int id);            // emit dataChanged for that row
    void remove(int id);
    void removeFinished();
    int probing() const { return countState(Job::Probing); }
    int pending() const { return countState(Job::Pending); }
    int running() const { return countState(Job::Running); }
    int done() const { return countState(Job::Done); }
    int failed() const { return countState(Job::Failed); }
    int cancelled() const { return countState(Job::Cancelled); }
    static QString stateName(Job::State s);

signals:
    void countsChanged();

private:
    int countState(Job::State s) const;
    QList<Job> jobs_;
    int nextId_ = 1;
};

}  // namespace transcode
