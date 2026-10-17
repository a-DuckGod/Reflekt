// Semantic diff between two scenes: nodes are matched by id (not array index),
// bookkeeping fields (revision, timestamps, positions) are ignored.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

namespace studio {

struct DiffRow {
    enum Kind { Added, Removed, Changed } kind;
    QString path;     // e.g. "venc › options › cq"
    QString before;   // empty for Added
    QString after;    // empty for Removed
};

QList<DiffRow> diffScenes(const QJsonObject& a, const QJsonObject& b);

}  // namespace studio
