#include "JsonDiff.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>

namespace studio {

namespace {

QString show(const QJsonValue& v) {
    if (v.isString()) return v.toString();
    if (v.isDouble()) return QString::number(v.toDouble());
    if (v.isBool()) return v.toBool() ? "true" : "false";
    if (v.isNull() || v.isUndefined()) return "null";
    return QString::fromUtf8(QJsonDocument(v.isArray() ? QJsonDocument(v.toArray()) : QJsonDocument(v.toObject())).toJson(QJsonDocument::Compact));
}

void flatten(const QJsonValue& v, const QString& path, QMap<QString, QString>& out) {
    if (v.isObject()) {
        QJsonObject o = v.toObject();
        if (o.isEmpty()) { out[path] = "{}"; return; }
        for (auto it = o.begin(); it != o.end(); ++it) flatten(it.value(), path.isEmpty() ? it.key() : path + " › " + it.key(), out);
    } else {
        out[path] = show(v);
    }
}

QMap<QString, QString> flattenScene(const QJsonObject& s) {
    static const QSet<QString> ignore = {"revision", "modifiedAt", "createdAt", "createdWith", "id", "origin", "quick"};
    QMap<QString, QString> out;
    for (auto it = s.begin(); it != s.end(); ++it) {
        if (ignore.contains(it.key()) || it.key() == "nodes" || it.key() == "links") continue;
        flatten(it.value(), it.key(), out);
    }
    for (const auto& nv : s["nodes"].toArray()) {
        QJsonObject n = nv.toObject();
        QString id = n["id"].toString();
        out[id + " › type"] = n["type"].toString();
        out[id + " › label"] = n["label"].toString();
        out[id + " › enabled"] = n.value("enabled").toBool(true) ? "true" : "false";
        flatten(n["data"], id, out);
    }
    for (const auto& lv : s["links"].toArray()) {
        QJsonObject l = lv.toObject();
        QString key = "link › " + l["to"].toObject()["node"].toString() + "." + l["to"].toObject()["pin"].toString();
        out[key] = l["from"].toObject()["node"].toString();
    }
    return out;
}

}  // namespace

QList<DiffRow> diffScenes(const QJsonObject& a, const QJsonObject& b) {
    auto fa = flattenScene(a), fb = flattenScene(b);
    QList<DiffRow> rows;
    for (auto it = fa.begin(); it != fa.end(); ++it) {
        auto jt = fb.find(it.key());
        if (jt == fb.end()) rows.append({DiffRow::Removed, it.key(), it.value(), {}});
        else if (jt.value() != it.value()) rows.append({DiffRow::Changed, it.key(), it.value(), jt.value()});
    }
    for (auto it = fb.begin(); it != fb.end(); ++it)
        if (!fa.contains(it.key())) rows.append({DiffRow::Added, it.key(), {}, it.value()});
    std::sort(rows.begin(), rows.end(), [](const DiffRow& x, const DiffRow& y) { return x.path < y.path; });
    return rows;
}

}  // namespace studio
