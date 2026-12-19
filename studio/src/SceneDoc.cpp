#include "SceneDoc.h"

#include "Estimate.h"
#include "QuickGen.h"

#include <QFile>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace studio {

namespace {

QString typeMediaOrData(const QJsonObject& n) {
    QString t = n["type"].toString();
    if (t == "input.video") return "video";
    if (t == "input.audio") return "audio";
    if (t == "filter" || t == "encoder") return n["data"].toObject()["media"].toString();
    return "data";
}

int pinIndex(const QString& pin) {
    static const QRegularExpression re("^in(\\d+)$");
    auto m = re.match(pin);
    return m.hasMatch() ? m.captured(1).toInt() : -1;
}

QString shortOptions(const QJsonObject& data, int max = 3) {
    QStringList parts;
    QJsonObject o = data["options"].toObject();
    for (auto it = o.begin(); it != o.end() && parts.size() < max; ++it) parts << it.key() + "=" + it.value().toString();
    return parts.join("  ");
}

}  // namespace

SceneDoc::SceneDoc(const QJsonObject& scene, QObject* parent) : QObject(parent), doc_(scene), saved_(scene), diskBase_(scene) {
    validateTimer_.setSingleShot(true);
    validateTimer_.setInterval(150);
    connect(&validateTimer_, &QTimer::timeout, this, &SceneDoc::validateNow);
    validateNow();
}

// ------------------------------------------------------------------ derived views

QJsonObject SceneDoc::nodeObj(const QString& id) const {
    for (const auto& v : doc_["nodes"].toArray())
        if (v.toObject()["id"].toString() == id) return v.toObject();
    return {};
}

QString SceneDoc::mediaOf(const QJsonObject& node) const { return typeMediaOrData(node); }

QVariantMap SceneDoc::buildNodeMap(const QJsonObject& n, const QStringList& pins, const QString& statusSev, const QString& statusText) const {
    const QJsonObject d = n["data"].toObject();
    const QString type = n["type"].toString(), id = n["id"].toString();
    QVariantMap m;
    m["id"] = id;
    m["type"] = type;
    m["label"] = n["label"].toString(id);
    m["enabled"] = n.value("enabled").toBool(true);
    m["x"] = n["position"].toObject()["x"].toDouble();
    m["y"] = n["position"].toObject()["y"].toDouble();
    m["media"] = mediaOf(n);
    m["data"] = d.toVariantMap();
    QString title, sub;
    QStringList ins;
    bool hasOut = true;
    if (type == "input.video") {
        title = tr("Video input");
        sub = d["colorTransfer"].toString("auto") == "smpte2084" ? tr("HDR PQ") : d["colorTransfer"].toString() == "arib-std-b67" ? tr("HDR HLG")
                                                                                                                                    : tr("Track %1 · %2").arg(d["track"].toInt()).arg(d["colorSpace"].toString("auto"));
    } else if (type == "input.audio") {
        title = tr("Audio input");
        QJsonValue t = d["tracks"];
        sub = t.isString() ? tr("Sequence mix") : tr("Track %1").arg(t.toArray().isEmpty() ? 0 : t.toArray()[0].toInt());
    } else if (type == "filter") {
        title = d["filter"].toString();
        sub = shortOptions(d);
        if (sub.isEmpty()) sub = d["raw"].toString();
        ins << "in";
    } else if (type == "encoder") {
        title = d["encoder"].toString();
        QStringList bits;
        QJsonObject o = d["options"].toObject(), g = d["global"].toObject();
        if (o.contains("cq")) bits << "CQ " + o["cq"].toString();
        if (o.contains("crf")) bits << "CRF " + o["crf"].toString();
        if (g.contains("bitrate")) bits << g["bitrate"].toString();
        if (o.contains("preset")) bits << o["preset"].toString();
        if (d.contains("pixelFormat")) bits << d["pixelFormat"].toString();
        if (d.contains("channelLayout")) bits << d["channelLayout"].toString();
        sub = bits.join(" · ");
        ins << "in";
    } else if (type == "muxer") {
        title = d["format"].toString();
        sub = shortOptions(d, 2);
        QList<int> used;
        for (const auto& p : pins) if (pinIndex(p) >= 0) used << pinIndex(p);
        std::sort(used.begin(), used.end());
        for (int i : used) ins << "in" + QString::number(i);
        int next = 0;
        while (used.contains(next)) ++next;
        ins << "in" + QString::number(next);
    } else if (type == "output.file") {
        title = tr("File");
        sub = d["filename"].toString("{host_path}");
        ins << "in";
        hasOut = false;
    } else if (type == "output.network") {
        title = tr("Network");
        sub = d["url"].toString();
        ins << "in";
        hasOut = false;
    } else if (type == "postprocess") {
        title = tr("Post-process");
        sub = d["command"].toString();
        hasOut = false;
    }
    m["title"] = title;
    m["subtitle"] = sub;
    m["inputs"] = ins;
    m["connectedInputs"] = pins;
    m["hasOutput"] = hasOut;
    m["status"] = statusSev;
    m["statusText"] = statusText;
    return m;
}

QVariantMap SceneDoc::node(const QString& id) const {
    const QJsonObject n = nodeObj(id);
    if (n.isEmpty()) return {};
    auto rank = [](const QString& s) { return s == "error" ? 3 : s == "warning" ? 2 : s == "info" ? 1 : 0; };
    QString sev, msg;
    for (const auto& f : findings_) {
        const QVariantMap m = f.toMap();
        if (m["nodeId"].toString() != id) continue;
        const QString s = m["severity"].toString();
        if (rank(s) > rank(sev)) {
            sev = s;
            msg = m["message"].toString();
        }
    }
    QStringList pins;
    if (n["type"].toString() == "muxer") {
        for (const auto& lv : doc_["links"].toArray()) {
            const QJsonObject to = lv.toObject()["to"].toObject();
            if (to["node"].toString() == id) pins << to["pin"].toString();
        }
    }
    return buildNodeMap(n, pins, sev, msg);
}

QVariantList SceneDoc::nodes() const {
    // Worst finding per node -> badge on the node.
    QMap<QString, QPair<QString, QString>> status;  // id -> (severity, message)
    auto rank = [](const QString& s) { return s == "error" ? 3 : s == "warning" ? 2 : s == "info" ? 1 : 0; };
    for (const auto& f : findings_) {
        QVariantMap m = f.toMap();
        QString id = m["nodeId"].toString(), sev = m["severity"].toString();
        if (rank(sev) > rank(status.value(id).first)) status[id] = {sev, m["message"].toString()};
    }
    // Which input pins of each node are connected.
    QMap<QString, QStringList> connectedPins;
    for (const auto& lv : doc_["links"].toArray()) {
        QJsonObject to = lv.toObject()["to"].toObject();
        connectedPins[to["node"].toString()] << to["pin"].toString();
    }

    QVariantList out;
    for (const auto& v : doc_["nodes"].toArray()) {
        const QJsonObject n = v.toObject();
        const QString id = n["id"].toString();
        const auto st = status.value(id);
        out << buildNodeMap(n, connectedPins.value(id), st.first, st.second);
    }
    return out;
}

QVariantList SceneDoc::links() const {
    QVariantList out;
    for (const auto& lv : doc_["links"].toArray()) {
        QJsonObject l = lv.toObject();
        QString from = l["from"].toObject()["node"].toString();
        out << QVariantMap{{"from", from}, {"to", l["to"].toObject()["node"].toString()},
                           {"toPin", l["to"].toObject()["pin"].toString()}, {"media", mediaOf(nodeObj(from))}};
    }
    return out;
}

QVariantMap SceneDoc::estimate() const {
    SizeEstimate e = estimateSize(doc_);
    if (!e.valid) return {};
    return {{"mbPerMinute", e.targetSizeMB > 0 ? 0.0 : e.mbPerMinute}, {"low", e.lowMbPerMinute}, {"high", e.highMbPerMinute},
            {"videoMbps", e.videoMbps}, {"audioKbps", e.audioKbps}, {"targetSizeMB", e.targetSizeMB}, {"basis", e.basis}};
}

QString SceneDoc::jsonText() const { return QString::fromUtf8(QJsonDocument(doc_).toJson(QJsonDocument::Indented)); }

// ------------------------------------------------------------------ editing core

void SceneDoc::apply(const QString& text, const std::function<void(QJsonObject&)>& edit, bool graphEdit) {
    if (readOnly()) return;
    QJsonObject before = doc_;
    QJsonObject after = doc_;
    edit(after);
    // Editing the graph by hand detaches it from the Quick settings (they stay recorded).
    if (graphEdit && after.contains("quick")) {
        QJsonObject q = after["quick"].toObject();
        if (!q["detached"].toBool()) {
            q["detached"] = true;
            after["quick"] = q;
        }
    }
    if (after == before) return;
    history_.resize(pos_);
    history_.append({before, after, text});
    pos_ = history_.size();
    setDoc(after);
}

void SceneDoc::setDoc(const QJsonObject& d) {
    doc_ = d;
    emit changed();
    scheduleValidate();
}

void SceneDoc::undo() {
    if (!canUndo()) return;
    --pos_;
    setDoc(history_[pos_].before);
}

void SceneDoc::redo() {
    if (!canRedo()) return;
    setDoc(history_[pos_].after);
    ++pos_;
}

void SceneDoc::scheduleValidate() { validateTimer_.start(); }

void SceneDoc::validateNow() {
    Validation v = Core::instance().validate(doc_);
    findings_.clear();
    errors_ = warnings_ = 0;
    if (!v.parsed) {
        findings_ << QVariantMap{{"severity", "error"}, {"nodeId", ""}, {"code", "E_PARSE"}, {"message", v.parseError}, {"overridable", false}};
        errors_ = 1;
    }
    for (const auto& f : v.findings) {
        QVariantMap m = f.toObject().toVariantMap();
        if (m["severity"] == "error") ++errors_;
        if (m["severity"] == "warning") ++warnings_;
        findings_ << m;
    }
    summary_ = v.summary;
    extension_ = v.extension;
    emit validated();
    emit changed();  // node badges depend on findings
}

QString SceneDoc::nextId(const QString& base) const {
    QSet<QString> ids;
    for (const auto& v : doc_["nodes"].toArray()) ids.insert(v.toObject()["id"].toString());
    if (!ids.contains(base)) return base;
    for (int i = 2;; ++i)
        if (!ids.contains(base + QString::number(i))) return base + QString::number(i);
}

// ------------------------------------------------------------------ edits

static void editNode(QJsonObject& doc, const QString& id, const std::function<void(QJsonObject&)>& f) {
    QJsonArray nodes = doc["nodes"].toArray();
    for (int i = 0; i < nodes.size(); ++i) {
        QJsonObject n = nodes[i].toObject();
        if (n["id"].toString() == id) {
            f(n);
            nodes[i] = n;
            break;
        }
    }
    doc["nodes"] = nodes;
}

void SceneDoc::setName(const QString& n) {
    if (n == name() || n.trimmed().isEmpty()) return;
    apply(tr("Rename scene"), [&](QJsonObject& d) { d["name"] = n.trimmed(); }, false);
}

void SceneDoc::setDescription(const QString& t) {
    if (t == description()) return;
    apply(tr("Edit description"), [&](QJsonObject& d) { d["description"] = t; }, false);
}

void SceneDoc::setNodeField(const QString& id, const QString& key, const QVariant& value) {
    apply(tr("Change %1").arg(key), [&](QJsonObject& d) {
        editNode(d, id, [&](QJsonObject& n) {
            QJsonObject data = n["data"].toObject();
            if (!value.isValid() || value.isNull() || (value.typeId() == QMetaType::QString && value.toString().isEmpty())) data.remove(key);
            else data[key] = QJsonValue::fromVariant(value);
            n["data"] = data;
        });
    });
}

void SceneDoc::setNodeSub(const QString& id, const QString& group, const QString& key, const QVariant& value) {
    apply(tr("Change %1").arg(key), [&](QJsonObject& d) {
        editNode(d, id, [&](QJsonObject& n) {
            QJsonObject data = n["data"].toObject();
            QJsonObject g = data[group].toObject();
            bool empty = !value.isValid() || value.isNull() || (value.typeId() == QMetaType::QString && value.toString().isEmpty());
            if (empty) g.remove(key);
            else if (group == "options" || group == "protocolOptions" || group == "metadata") g[key] = value.toString();  // AVOptions are strings
            else g[key] = QJsonValue::fromVariant(value);
            if (g.isEmpty()) data.remove(group);
            else data[group] = g;
            n["data"] = data;
        });
    });
}

void SceneDoc::setNodeLabel(const QString& id, const QString& label) {
    apply(tr("Rename node"), [&](QJsonObject& d) { editNode(d, id, [&](QJsonObject& n) { n["label"] = label; }); }, false);
}

void SceneDoc::setNodeEnabled(const QString& id, bool enabled) {
    apply(enabled ? tr("Enable node") : tr("Disable node"),
          [&](QJsonObject& d) { editNode(d, id, [&](QJsonObject& n) { if (enabled) n.remove("enabled"); else n["enabled"] = false; }); });
}

void SceneDoc::moveNode(const QString& id, double x, double y) {
    apply(tr("Move node"), [&](QJsonObject& d) {
        editNode(d, id, [&](QJsonObject& n) { n["position"] = QJsonObject{{"x", std::round(x)}, {"y", std::round(y)}}; });
    }, false);
}

QString SceneDoc::addNode(const QString& type, const QVariantMap& data, double x, double y) {
    if (readOnly()) return {};
    QString base = type == "input.video" ? "vin" : type == "input.audio" ? "ain" : type == "filter" ? "flt" : type == "encoder" ? "enc"
                 : type == "muxer" ? "mux" : type.startsWith("output") ? "out" : "post";
    QString id = nextId(base);
    QString label = data.value("encoder", data.value("filter", data.value("format"))).toString();
    apply(tr("Add node"), [&](QJsonObject& d) {
        QJsonArray nodes = d["nodes"].toArray();
        nodes.append(QJsonObject{{"id", id}, {"type", type}, {"label", label.isEmpty() ? id : label},
                                 {"position", QJsonObject{{"x", std::round(x)}, {"y", std::round(y)}}},
                                 {"data", QJsonObject::fromVariantMap(data)}});
        d["nodes"] = nodes;
    });
    return id;
}

void SceneDoc::removeNode(const QString& id) {
    apply(tr("Delete node"), [&](QJsonObject& d) {
        QJsonArray nodes, links;
        for (const auto& v : d["nodes"].toArray()) if (v.toObject()["id"].toString() != id) nodes.append(v);
        for (const auto& v : d["links"].toArray()) {
            QJsonObject l = v.toObject();
            if (l["from"].toObject()["node"].toString() != id && l["to"].toObject()["node"].toString() != id) links.append(v);
        }
        d["nodes"] = nodes;
        d["links"] = links;
        QJsonArray ov;
        for (const auto& v : d["validationOverrides"].toArray()) if (v.toObject()["nodeId"].toString() != id) ov.append(v);
        if (ov.isEmpty()) d.remove("validationOverrides"); else d["validationOverrides"] = ov;
    });
}

QString SceneDoc::canConnect(const QString& fromId, const QString& toId) const {
    if (fromId == toId) return tr("A node can't connect to itself.");
    QJsonObject a = nodeObj(fromId), b = nodeObj(toId);
    if (a.isEmpty() || b.isEmpty()) return tr("Unknown node.");
    QString ta = a["type"].toString(), tb = b["type"].toString();
    if (ta.startsWith("output") || ta == "postprocess") return tr("%1 has no output.").arg(a["label"].toString());
    const bool aMedia = ta.startsWith("input") || ta == "filter";
    if (tb == "filter" || tb == "encoder") {
        if (!aMedia) return tr("Filters and encoders take video or audio from an input or a filter.");
        if (mediaOf(a) != mediaOf(b)) return tr("%1 carries %2, %3 expects %4.").arg(a["label"].toString(), mediaOf(a), b["label"].toString(), mediaOf(b));
    } else if (tb == "muxer") {
        if (ta != "encoder") return tr("Containers take encoded streams: connect an encoder.");
        for (const auto& lv : doc_["links"].toArray()) {
            QJsonObject l = lv.toObject();
            if (l["from"].toObject()["node"].toString() == fromId && l["to"].toObject()["node"].toString() == toId)
                return tr("Already connected.");
        }
    } else if (tb.startsWith("output")) {
        if (ta != "muxer") return tr("Outputs take a container: connect a muxer.");
    } else {
        return tr("%1 has no input.").arg(b["label"].toString());
    }
    // No loops: 'to' must not already feed 'from'.
    QSet<QString> seen;
    QStringList stack{fromId};
    while (!stack.isEmpty()) {
        QString cur = stack.takeLast();
        if (cur == toId) return tr("That would create a loop.");
        if (seen.contains(cur)) continue;
        seen.insert(cur);
        for (const auto& lv : doc_["links"].toArray()) {
            QJsonObject l = lv.toObject();
            if (l["to"].toObject()["node"].toString() == cur) stack << l["from"].toObject()["node"].toString();
        }
    }
    return {};
}

bool SceneDoc::connectNodes(const QString& fromId, const QString& toId) {
    if (readOnly() || !canConnect(fromId, toId).isEmpty()) return false;
    const bool toMux = nodeObj(toId)["type"] == "muxer";
    apply(tr("Connect"), [&](QJsonObject& d) {
        QJsonArray links;
        QSet<int> used;
        for (const auto& v : d["links"].toArray()) {
            QJsonObject to = v.toObject()["to"].toObject();
            if (to["node"].toString() == toId) {
                if (!toMux) continue;  // single-input nodes: the new link replaces the old one
                used.insert(pinIndex(to["pin"].toString()));
            }
            links.append(v);
        }
        QString pin = "in";
        if (toMux) {
            int i = 0;
            while (used.contains(i)) ++i;
            pin = "in" + QString::number(i);
        }
        links.append(QJsonObject{{"from", QJsonObject{{"node", fromId}, {"pin", "out"}}}, {"to", QJsonObject{{"node", toId}, {"pin", pin}}}});
        d["links"] = links;
    });
    return true;
}

void SceneDoc::disconnectInput(const QString& toId, const QString& toPin) {
    apply(tr("Disconnect"), [&](QJsonObject& d) {
        QJsonArray links;
        for (const auto& v : d["links"].toArray()) {
            QJsonObject to = v.toObject()["to"].toObject();
            if (to["node"].toString() == toId && to["pin"].toString() == toPin) continue;
            links.append(v);
        }
        d["links"] = links;
    });
}

bool SceneDoc::isCommandTrusted(const QString& nodeId) const {
    QJsonObject data = nodeObj(nodeId)["data"].toObject();
    QString cmd = data["command"].toString();
    return !cmd.isEmpty() && Core::instance().isCommandTrusted(cmd, data["workingDir"].toString());
}

void SceneDoc::setCommandTrusted(const QString& nodeId, bool trusted) {
    QJsonObject data = nodeObj(nodeId)["data"].toObject();
    QString cmd = data["command"].toString();
    if (cmd.isEmpty()) return;
    Core::instance().setCommandTrusted(cmd, data["workingDir"].toString(), trusted);
    emit changed();  // the inspector's approval state
    scheduleValidate();
}

bool SceneDoc::isDestinationTrusted(const QString& kind, const QString& value) const {
    return Core::instance().isDestinationTrusted(kind, value);
}

void SceneDoc::setDestinationTrusted(const QString& kind, const QString& value, bool trusted) {
    if (value.isEmpty()) return;
    Core::instance().setDestinationTrusted(kind, value, trusted);
    emit changed();  // the inspector's approval state
    scheduleValidate();
}

void SceneDoc::allowFinding(const QString& code, const QString& nodeId) {
    apply(tr("Allow %1").arg(code), [&](QJsonObject& d) {
        QJsonArray ov = d["validationOverrides"].toArray();
        ov.append(QJsonObject{{"code", code}, {"nodeId", nodeId}});
        d["validationOverrides"] = ov;
    }, false);
}

void SceneDoc::applyQuick(const QVariantMap& settings) {
    QuickSettings s = QuickSettings::fromJson(QJsonObject::fromVariantMap(settings));
    QSet<QString> have;
    for (const auto& e : Core::instance().capabilities()["encoders"].toArray()) {
        QJsonObject o = e.toObject();
        if (o["usable"].toBool(true)) have.insert(o["name"].toString());
    }
    QuickResult r = generateQuick(s, have);
    quickNotes_ = r.notes;
    apply(tr("Quick settings"), [&](QJsonObject& d) {
        d["nodes"] = r.scene["nodes"];
        d["links"] = r.scene["links"];
        d["quick"] = r.scene["quick"];
        d.remove("validationOverrides");
    }, false);
}

// ------------------------------------------------------------------ persistence

bool SceneDoc::save() {
    if (readOnly()) {
        saveError_ = tr("This scene was made by a newer Reflekt and is read-only.");
        emit changed();
        return false;
    }
    // Changed on disk since we loaded it (another app, Notepad, a sync tool)? Don't overwrite it silently.
    QJsonObject disk = Core::instance().readScene(sceneId());
    if (!disk.isEmpty() && !diskBase_.isEmpty() && disk != diskBase_) {
        changedOnDisk_ = true;
        emit changed();
        return false;
    }
    qint64 rev = 0;
    QString err;
    if (!Core::instance().saveScene(doc_, saved_["revision"].toInteger(), &rev, &err)) {
        saveError_ = err;
        if (err.contains("changed on disk")) changedOnDisk_ = true;
        emit changed();
        return false;
    }
    doc_["revision"] = rev;
    saved_ = doc_;
    diskBase_ = Core::instance().readScene(sceneId());  // as written (the store adds modifiedAt)
    saveError_.clear();
    changedOnDisk_ = false;
    emit changed();
    emit saved();
    return true;
}

void SceneDoc::reloadFromStore() {
    QJsonObject disk = Core::instance().readScene(sceneId());
    if (disk.isEmpty()) return;
    history_.clear();
    pos_ = 0;
    saved_ = disk;
    diskBase_ = disk;
    changedOnDisk_ = false;
    saveError_.clear();
    setDoc(disk);
}

void SceneDoc::onStoreChanged() {
    QJsonObject disk = Core::instance().readScene(sceneId());
    if (disk.isEmpty() || disk == diskBase_) return;  // our own save, or nothing new
    if (!dirty()) {
        reloadFromStore();  // someone else (Premiere, another Studio) saved: follow it
    } else {
        changedOnDisk_ = true;
        emit changed();
    }
}

bool SceneDoc::exportTo(const QString& filePath) const {
    const QByteArray bytes = QJsonDocument(doc_).toJson(QJsonDocument::Indented);
    QSaveFile f(filePath);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}

}  // namespace studio

namespace studio {
bool SceneDoc::overwriteStore() {
    const QJsonObject oldSaved = saved_;
    const QJsonObject oldBase = diskBase_;
    QJsonObject disk = Core::instance().readScene(sceneId());
    saved_["revision"] = disk.isEmpty() ? 0 : disk["revision"].toInteger();
    diskBase_ = disk;  // the user chose to replace what's there
    if (!save()) {
        saved_ = oldSaved;
        diskBase_ = oldBase;
        return false;
    }
    return true;
}

QString SceneDoc::ffmpegArgs(const QString& id) const {
    const QJsonObject n = nodeObj(id);
    const QJsonObject d = n["data"].toObject();
    const QString type = n["type"].toString();
    QStringList out;
    auto quoted = [](const QString& v) {
        static const QRegularExpression plain("^[A-Za-z0-9_.,:=+@%/-]+$");
        if (plain.match(v).hasMatch()) return v;
        QString q = v;
        return "\"" + q.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
    };
    auto arg = [&](const QString& flag, const QJsonValue& v) {
        if (v.isString() && !v.toString().isEmpty()) out << flag << quoted(v.toString());
        else if (v.isDouble()) out << flag << QString::number(v.toInteger());
    };
    // The core passes on only string-valued options (see export.cpp dict_from).
    auto options = [&] {
        const QJsonObject o = d["options"].toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            if (it.value().isString()) out << "-" + it.key() << quoted(it.value().toString());
    };
    if (type == "encoder") {
        const bool video = d["media"].toString() == "video";
        const QJsonObject g = d["global"].toObject();
        arg(video ? "-c:v" : "-c:a", d["encoder"]);
        if (video) {
            arg("-pix_fmt", d["pixelFormat"]);
        } else {
            arg("-sample_fmt", d["sampleFormat"]);
            arg("-ar", d["sampleRate"]);
            arg("-channel_layout", d["channelLayout"]);
        }
        arg(video ? "-b:v" : "-b:a", g["bitrate"]);
        if (video) {
            arg("-maxrate", g["maxrate"]);
            arg("-bufsize", g["bufsize"]);
            arg("-g", g["g"]);
            arg("-bf", g["bf"]);
        }
        arg("-threads", g["threads"]);
        if (video) {
            arg("-slices", g["slices"]);
            arg("-tag:v", g["codecTag"]);
        }
        if (d["allowExperimental"].toBool()) out << "-strict" << "experimental";
        options();
    } else if (type == "muxer") {
        arg("-f", d["format"]);
        options();
    }
    return out.join(' ');
}

}  // namespace studio
