// One open scene in Reflekt Studio: the JSON document, its undo history,
// validation results and save state. Every edit goes through apply(), which
// records an undo step and re-validates; QML only sees derived properties.
#pragma once

#include "Core.h"

#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <functional>

namespace studio {

class SceneDoc : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString sceneId READ sceneId NOTIFY changed)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed)
    Q_PROPERTY(QString description READ description WRITE setDescription NOTIFY changed)
    Q_PROPERTY(qint64 revision READ revision NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(bool readOnly READ readOnly NOTIFY changed)
    Q_PROPERTY(bool changedOnDisk READ changedOnDisk NOTIFY changed)
    Q_PROPERTY(QString saveError READ saveError NOTIFY changed)
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY changed)
    Q_PROPERTY(QVariantList links READ links NOTIFY changed)
    Q_PROPERTY(QVariantList findings READ findings NOTIFY validated)
    Q_PROPERTY(int errorCount READ errorCount NOTIFY validated)
    Q_PROPERTY(int warningCount READ warningCount NOTIFY validated)
    Q_PROPERTY(QString summary READ summary NOTIFY validated)
    Q_PROPERTY(QString extension READ extension NOTIFY validated)
    Q_PROPERTY(QVariantMap estimate READ estimate NOTIFY changed)
    Q_PROPERTY(QVariantMap quick READ quick NOTIFY changed)
    Q_PROPERTY(bool quickDetached READ quickDetached NOTIFY changed)
    Q_PROPERTY(QStringList quickNotes READ quickNotes NOTIFY changed)
    Q_PROPERTY(QString json READ jsonText NOTIFY changed)
    Q_PROPERTY(QJsonObject document READ document NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(QString undoText READ undoText NOTIFY changed)
    Q_PROPERTY(QString redoText READ redoText NOTIFY changed)

public:
    explicit SceneDoc(const QJsonObject& scene, QObject* parent = nullptr);

    QString sceneId() const { return doc_["id"].toString(); }
    QString name() const { return doc_["name"].toString(); }
    QString description() const { return doc_["description"].toString(); }
    qint64 revision() const { return doc_["revision"].toInteger(); }
    bool dirty() const { return doc_ != saved_; }
    bool readOnly() const { return doc_["schemaVersion"].toInt() > 1; }
    bool changedOnDisk() const { return changedOnDisk_; }
    QString saveError() const { return saveError_; }
    QVariantList nodes() const;
    QVariantList links() const;
    QVariantList findings() const { return findings_; }
    int errorCount() const { return errors_; }
    int warningCount() const { return warnings_; }
    QString summary() const { return summary_; }
    QString extension() const { return extension_; }
    QVariantMap estimate() const;
    QVariantMap quick() const { return doc_["quick"].toObject().toVariantMap(); }
    bool quickDetached() const { return doc_.contains("quick") && doc_["quick"].toObject()["detached"].toBool(); }
    QStringList quickNotes() const { return quickNotes_; }
    // The choices generateQuick made for a scene created already built (Studio::newQuickScene).
    void setQuickNotes(const QStringList& notes) { quickNotes_ = notes; emit changed(); }
    QString jsonText() const;
    bool canUndo() const { return pos_ > 0; }
    bool canRedo() const { return pos_ < history_.size(); }
    QString undoText() const { return canUndo() ? history_[pos_ - 1].text : QString(); }
    QString redoText() const { return canRedo() ? history_[pos_].text : QString(); }

    const QJsonObject& document() const { return doc_; }

    void retranslate() { emit changed(); }  // node titles are translated when the list is built

    void setName(const QString& n);
    void setDescription(const QString& d);

    // ---- node editing (all undoable) ----
    Q_INVOKABLE QVariantMap node(const QString& id) const;
    // An encoder or muxer node's settings as the ffmpeg command-line arguments that mean the
    // same (empty for other nodes). For reading and copying: Reflekt doesn't run ffmpeg.exe.
    Q_INVOKABLE QString ffmpegArgs(const QString& id) const;
    Q_INVOKABLE void setNodeField(const QString& id, const QString& key, const QVariant& value);     // data[key]; null removes
    Q_INVOKABLE void setNodeSub(const QString& id, const QString& group, const QString& key, const QVariant& value);  // data[group][key]
    Q_INVOKABLE void setNodeLabel(const QString& id, const QString& label);
    Q_INVOKABLE void setNodeEnabled(const QString& id, bool enabled);
    Q_INVOKABLE void moveNode(const QString& id, double x, double y);
    Q_INVOKABLE QString addNode(const QString& type, const QVariantMap& data, double x, double y);
    Q_INVOKABLE void removeNode(const QString& id);
    Q_INVOKABLE QString canConnect(const QString& fromId, const QString& toId) const;  // "" if OK, else reason
    Q_INVOKABLE bool connectNodes(const QString& fromId, const QString& toId);
    Q_INVOKABLE void disconnectInput(const QString& toId, const QString& toPin);
    Q_INVOKABLE void allowFinding(const QString& code, const QString& nodeId);  // adds a validationOverride
    // Post-process commands run only when approved on this PC (see core postprocess.h).
    Q_INVOKABLE bool isCommandTrusted(const QString& nodeId) const;
    Q_INVOKABLE void setCommandTrusted(const QString& nodeId, bool trusted);
    // Output destinations ("network" URL, "file" name pattern, "attachment" path) need the same
    // approval. Approving a value that needs none (a file name inside the export folder) records nothing.
    Q_INVOKABLE bool isDestinationTrusted(const QString& kind, const QString& value) const;
    Q_INVOKABLE void setDestinationTrusted(const QString& kind, const QString& value, bool trusted);

    // ---- modes ----
    Q_INVOKABLE void applyQuick(const QVariantMap& settings);  // regenerates the graph (undoable)

    // ---- history / persistence ----
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE bool save();
    Q_INVOKABLE void reloadFromStore();
    Q_INVOKABLE bool overwriteStore();  // conflict: keep this version, replacing the newer one on disk
    Q_INVOKABLE bool exportTo(const QString& filePath) const;

    // Called by Studio when the store file of this scene changed on disk.
    void onStoreChanged();

signals:
    void changed();
    void validated();
    void saved();

private:
    struct Step {
        QJsonObject before, after;
        QString text;
    };
    void apply(const QString& text, const std::function<void(QJsonObject&)>& edit, bool graphEdit = true);
    void setDoc(const QJsonObject& d);
    void scheduleValidate();
    void validateNow();
    QJsonObject nodeObj(const QString& id) const;
    QVariantMap buildNodeMap(const QJsonObject& n, const QStringList& pins, const QString& statusSev, const QString& statusText) const;
    QString mediaOf(const QJsonObject& node) const;
    QString nextId(const QString& base) const;

    QJsonObject doc_, saved_;
    // The file on disk exactly as this document last loaded or wrote it. Any other
    // content means someone else changed it, even if they left the revision alone.
    QJsonObject diskBase_;
    QVector<Step> history_;
    int pos_ = 0;
    QTimer validateTimer_;
    QVariantList findings_;
    QString summary_, extension_;
    int errors_ = 0, warnings_ = 0;
    QStringList quickNotes_;
    bool changedOnDisk_ = false;
    QString saveError_;
};

}  // namespace studio
