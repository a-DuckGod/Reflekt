#include "JobModel.h"

#include <QFileInfo>

namespace transcode {

QString JobModel::stateName(Job::State s) {
    switch (s) {
        case Job::Probing: return "probing";
        case Job::Pending: return "pending";
        case Job::Running: return "running";
        case Job::Done: return "done";
        case Job::Failed: return "failed";
        case Job::Cancelled: return "cancelled";
    }
    return "pending";
}

QHash<int, QByteArray> JobModel::roleNames() const {
    return {{IdRole, "jobId"},       {SourceRole, "source"},     {FileNameRole, "fileName"}, {SceneIdRole, "sceneId"},
            {OriginRole, "origin"},  {InfoRole, "info"},         {DurationRole, "duration"}, {StateRole, "jobState"},
            {StateNameRole, "stateName"}, {OutputRole, "output"}, {ProgressRole, "progress"}, {FpsRole, "fps"},
            {FramesRole, "frames"},  {BytesRole, "bytes"},       {ErrorRole, "error"},       {EtaRole, "eta"},
            {PassRole, "pass"},      {PassesRole, "passes"},     {GpuDecodeRole, "gpuDecode"}};
}

QVariant JobModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= jobs_.size()) return {};
    const Job& j = jobs_[index.row()];
    switch (role) {
        case IdRole: return j.id;
        case SourceRole: return j.source;
        case FileNameRole: return QFileInfo(j.source).fileName();
        case SceneIdRole: return j.sceneId;
        case OriginRole: return j.origin;
        case InfoRole: return j.info;
        case DurationRole: return j.durationSec;
        case StateRole: return int(j.state);
        case StateNameRole: return stateName(j.state);
        case OutputRole: return j.output;
        case ProgressRole: return j.progress;
        case FpsRole: return j.fps;
        case FramesRole: return j.frames;
        case BytesRole: return j.bytes;
        case ErrorRole: return j.error;
        case PassRole: return j.pass;
        case PassesRole: return j.passes;
        case GpuDecodeRole: return j.gpuDecode;
        case EtaRole: {
            // Seconds left, from progress so far (-1 while unknown).
            if (j.state != Job::Running || j.progress < 0.02 || !j.started.isValid()) return -1;
            const double remaining = std::max(0.0, 1.0 - j.progress);
            double elapsed = j.started.msecsTo(QDateTime::currentDateTime()) / 1000.0;
            return int(std::max(0.0, elapsed / j.progress * remaining));
        }
    }
    return {};
}

int JobModel::add(const Job& j) {
    beginInsertRows({}, int(jobs_.size()), int(jobs_.size()));
    Job n = j;
    n.id = nextId_++;
    jobs_.append(n);
    endInsertRows();
    emit countsChanged();
    return n.id;
}

Job* JobModel::find(int id) {
    for (auto& j : jobs_)
        if (j.id == id) return &j;
    return nullptr;
}

void JobModel::changed(int id) {
    for (int i = 0; i < jobs_.size(); ++i)
        if (jobs_[i].id == id) {
            emit dataChanged(index(i), index(i));
            emit countsChanged();
            return;
        }
}

void JobModel::remove(int id) {
    for (int i = 0; i < jobs_.size(); ++i)
        if (jobs_[i].id == id) {
            beginRemoveRows({}, i, i);
            jobs_.removeAt(i);
            endRemoveRows();
            emit countsChanged();
            return;
        }
}

void JobModel::removeFinished() {
    for (int i = int(jobs_.size()) - 1; i >= 0; --i) {
        auto s = jobs_[i].state;
        if (s == Job::Done || s == Job::Failed || s == Job::Cancelled) {
            beginRemoveRows({}, i, i);
            jobs_.removeAt(i);
            endRemoveRows();
        }
    }
    emit countsChanged();
}

int JobModel::countState(Job::State s) const {
    int n = 0;
    for (auto& j : jobs_)
        if (j.state == s) ++n;
    return n;
}

}  // namespace transcode
