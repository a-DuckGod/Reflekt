// Unit tests for the Studio backend (no UI): Quick generation, size estimate,
// semantic diff, and SceneDoc editing rules (connect, undo/redo, save conflicts).
#include "Core.h"
#include "Estimate.h"
#include "JsonDiff.h"
#include "QuickGen.h"
#include "SceneDoc.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace studio;

static QJsonObject loadLibrary(const QString& file) {
    QFile f(QStringLiteral(REFLEKT_SOURCE_LIBRARY) + "/" + file);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

static QJsonObject nodeById(const QJsonObject& scene, const QString& id) {
    for (const auto& v : scene["nodes"].toArray())
        if (v.toObject()["id"].toString() == id) return v.toObject();
    return {};
}

static QJsonObject firstOfType(const QJsonObject& scene, const QString& type, const QString& media = {}) {
    for (const auto& v : scene["nodes"].toArray()) {
        QJsonObject n = v.toObject();
        if (n["type"].toString() == type && (media.isEmpty() || n["data"].toObject()["media"].toString() == media)) return n;
    }
    return {};
}

class StudioTests : public QObject {
    Q_OBJECT
    QTemporaryDir store_;
    QSet<QString> allEncoders_{"hevc_nvenc", "h264_nvenc", "av1_nvenc", "libx264", "libx265", "aac", "libopus", "flac", "prores_ks", "pcm_s24le", "libmp3lame"};
    QSet<QString> cpuOnly_{"libx264", "libx265", "aac", "libopus", "flac", "prores_ks", "pcm_s24le", "libmp3lame"};

private slots:
    void initTestCase() {
        QVERIFY(store_.isValid());
        qputenv("REFLEKT_STORE_DIR", store_.path().toUtf8());
        QVERIFY2(Core::instance().ok(), qPrintable(Core::instance().error()));
    }

    // ---------------- Quick ----------------
    void quickYoutubeUsesNvencWhenAvailable() {
        QuickSettings s;
        QuickResult r = generateQuick(s, allEncoders_);
        QJsonObject venc = firstOfType(r.scene, "encoder", "video");
        QCOMPARE(venc["data"].toObject()["encoder"].toString(), QString("hevc_nvenc"));
        QVERIFY(firstOfType(r.scene, "muxer").size() > 0);
        QVERIFY(firstOfType(r.scene, "output.file").size() > 0);
        QCOMPARE(r.scene["quick"].toObject()["detached"].toBool(), false);
    }
    void quickFallsBackToCpuWithNote() {
        QuickSettings s;
        QuickResult r = generateQuick(s, cpuOnly_);
        QCOMPARE(firstOfType(r.scene, "encoder", "video")["data"].toObject()["encoder"].toString(), QString("libx265"));
        QVERIFY(!r.notes.isEmpty());
    }
    void quickQualityMapsToCq() {
        QuickSettings lo; lo.quality = 0;
        QuickSettings hi; hi.quality = 100;
        auto cq = [&](const QuickSettings& s) { return firstOfType(generateQuick(s, allEncoders_).scene, "encoder", "video")["data"].toObject()["options"].toObject()["cq"].toVariant().toInt(); };
        QCOMPARE(cq(lo), 32);
        QCOMPARE(cq(hi), 16);
    }
    void quickHdrPqIsTenBitWithMastering() {
        QuickSettings s; s.hdr = "pq";
        QuickResult r = generateQuick(s, allEncoders_);
        QJsonObject d = firstOfType(r.scene, "encoder", "video")["data"].toObject();
        QVERIFY(d["pixelFormat"].toString().contains("10") || d["pixelFormat"].toString() == "p010le");
        QVERIFY(d["sideData"].toObject().contains("masteringDisplay"));
        QCOMPARE(firstOfType(r.scene, "input.video")["data"].toObject()["colorTransfer"].toString(), QString("smpte2084"));
    }
    void quickEveryPlatformValidates() {
        for (const QString& p : quickPlatforms()) {
            QuickSettings s; s.platform = p;
            QJsonObject scene = generateQuick(s, allEncoders_).scene;
            scene["schemaVersion"] = 1;
            scene["id"] = "00000000-0000-4000-8000-0000000000aa";
            scene["name"] = p;
            Validation v = Core::instance().validate(scene);
            QVERIFY2(v.parsed, qPrintable(p + ": " + v.parseError));
            int errors = 0;
            for (const auto& f : v.findings) if (f.toObject()["severity"].toString() == "error") ++errors;
            // hevc_nvenc may be unusable on the test machine; only structural errors count.
            for (const auto& f : v.findings) {
                QJsonObject o = f.toObject();
                if (o["severity"].toString() == "error" && !o["code"].toString().contains("encoder"))
                    QFAIL(qPrintable(p + ": " + o["message"].toString()));
            }
            Q_UNUSED(errors);
        }
    }

    // ---------------- Estimate ----------------
    void estimateExplicitBitrate() {
        QJsonObject scene = loadLibrary("twitch-archive-nvenc-h264.json");
        QVERIFY(!scene.isEmpty());
        SizeEstimate e = estimateSize(scene);
        QVERIFY(e.valid);
        // 6 Mb/s video + 160..320 kb/s audio ≈ 46–48 MB/min
        QVERIFY2(e.mbPerMinute > 40 && e.mbPerMinute < 55, qPrintable(QString::number(e.mbPerMinute)));
    }
    void estimateProresIsLarge() {
        SizeEstimate e = estimateSize(loadLibrary("master-prores-422hq.json"));
        QVERIFY(e.valid);
        QVERIFY2(e.mbPerMinute > 1000, qPrintable(QString::number(e.mbPerMinute)));
    }
    void estimateRangeOrdered() {
        SizeEstimate e = estimateSize(loadLibrary("youtube-1080p60-nvenc-hevc.json"));
        QVERIFY(e.valid);
        QVERIFY(e.lowMbPerMinute <= e.mbPerMinute && e.mbPerMinute <= e.highMbPerMinute);
        QVERIFY(!e.basis.isEmpty());
    }

    // ---------------- Diff ----------------
    void diffIgnoresBookkeepingAndMatchesById() {
        QJsonObject a = loadLibrary("youtube-1080p60-nvenc-hevc.json");
        QJsonObject b = a;
        b["revision"] = 7;
        b["modifiedAt"] = "2030-01-01T00:00:00Z";
        // Reverse node order: matching by id means no differences.
        QJsonArray rev;
        for (const auto& n : a["nodes"].toArray()) rev.prepend(n);
        b["nodes"] = rev;
        QVERIFY(diffScenes(a, b).isEmpty());
    }
    void diffReportsOptionChange() {
        QJsonObject a = loadLibrary("youtube-1080p60-nvenc-hevc.json");
        QJsonObject b = a;
        QJsonArray nodes = b["nodes"].toArray();
        for (int i = 0; i < nodes.size(); ++i) {
            QJsonObject n = nodes[i].toObject();
            if (n["id"] == "venc") {
                QJsonObject d = n["data"].toObject(), o = d["options"].toObject();
                o["cq"] = "23";
                d["options"] = o; n["data"] = d; nodes[i] = n;
            }
        }
        b["nodes"] = nodes;
        auto rows = diffScenes(a, b);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].kind, DiffRow::Changed);
        QVERIFY(rows[0].path.contains("cq"));
        QCOMPARE(rows[0].after, QString("23"));
    }

    // ---------------- SceneDoc ----------------
    void docUndoRedo() {
        SceneDoc d(loadLibrary("youtube-1080p60-nvenc-hevc.json"));
        QVERIFY(!d.canUndo());
        d.setNodeSub("venc", "options", "cq", "25");
        QVERIFY(d.dirty());
        QVERIFY(d.canUndo());
        QCOMPARE(nodeById(d.document(), "venc")["data"].toObject()["options"].toObject()["cq"].toString(), QString("25"));
        d.undo();
        QVERIFY(!d.dirty());
        QVERIFY(d.canRedo());
        d.redo();
        QCOMPARE(nodeById(d.document(), "venc")["data"].toObject()["options"].toObject()["cq"].toString(), QString("25"));
        // A graph edit detaches Quick mode.
        QVERIFY(d.quickDetached());
    }
    void docConnectRules() {
        SceneDoc d(loadLibrary("youtube-1080p60-nvenc-hevc.json"));
        // audio input -> video encoder: media mismatch
        QString ain = firstOfType(d.document(), "input.audio")["id"].toString();
        QVERIFY(!d.canConnect(ain, "venc").isEmpty());
        // output -> anything: wrong direction
        QString out = firstOfType(d.document(), "output.file")["id"].toString();
        QVERIFY(!d.canConnect(out, "venc").isEmpty());
        // new filter between vin and venc is fine
        QString f = d.addNode("filter", {{"filter", "scale"}, {"media", "video"}}, 100, 200);
        QVERIFY(!f.isEmpty());
        QCOMPARE(d.canConnect("vin", f), QString());
        QVERIFY(d.connectNodes("vin", f));
        QVERIFY(d.connectNodes(f, "venc"));  // replaces vin -> venc
        int intoVenc = 0;
        for (const auto& l : d.document()["links"].toArray())
            if (l.toObject()["to"].toObject()["node"].toString() == "venc") ++intoVenc;
        QCOMPARE(intoVenc, 1);
        // loop
        QVERIFY(!d.canConnect("venc", f).isEmpty());
    }
    void docRemoveNodeDropsLinks() {
        SceneDoc d(loadLibrary("youtube-1080p60-nvenc-hevc.json"));
        d.removeNode("venc");
        for (const auto& l : d.document()["links"].toArray()) {
            QJsonObject o = l.toObject();
            QVERIFY(o["from"].toObject()["node"].toString() != "venc");
            QVERIFY(o["to"].toObject()["node"].toString() != "venc");
        }
        d.undo();
        QVERIFY(!nodeById(d.document(), "venc").isEmpty());
    }
    void docSaveConflict() {
        QJsonObject s = loadLibrary("discord-small-nvenc-h264.json");
        s["id"] = "00000000-0000-4000-8000-0000000000c1";
        s["revision"] = 0;
        qint64 rev = 0;
        QString err;
        QVERIFY2(Core::instance().saveScene(s, 0, &rev, &err), qPrintable(err));
        QJsonObject stored = Core::instance().readScene(s["id"].toString());
        SceneDoc mine(stored), theirs(stored);
        theirs.setName("Theirs");
        QVERIFY(theirs.save());
        mine.setName("Mine");
        QVERIFY(!mine.save());
        QVERIFY(mine.changedOnDisk());
        QVERIFY(mine.overwriteStore());
        QCOMPARE(Core::instance().readScene(s["id"].toString())["name"].toString(), QString("Mine"));
    }
    // Hand-test B4: an outside edit that leaves "revision" alone (Notepad, scripts, sync
    // tools) must not be overwritten silently.
    void docExternalEditSameRevision() {
        QJsonObject s = loadLibrary("discord-small-nvenc-h264.json");
        s["id"] = "00000000-0000-4000-8000-0000000000c2";
        qint64 rev = 0;
        QString err;
        QVERIFY2(Core::instance().saveScene(s, 0, &rev, &err), qPrintable(err));
        QJsonObject stored = Core::instance().readScene(s["id"].toString());
        auto writeOutside = [&](const QString& desc) {
            QJsonObject o = Core::instance().readScene(s["id"].toString());
            o["description"] = desc;  // same revision
            QFile f(Core::instance().storeDir() + "/scenes/" + s["id"].toString() + ".json");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QJsonDocument(o).toJson());
        };

        // Unsaved changes + outside edit: the banner comes when the store changes, before any save.
        SceneDoc doc(stored);
        doc.setName("Mine");
        writeOutside("edited in Notepad");
        doc.onStoreChanged();
        QVERIFY(doc.changedOnDisk());
        QVERIFY(!doc.save());
        QCOMPARE(Core::instance().readScene(s["id"].toString())["description"].toString(), QString("edited in Notepad"));

        // No unsaved changes: Studio simply follows the file.
        SceneDoc clean(Core::instance().readScene(s["id"].toString()));
        writeOutside("second outside edit");
        clean.onStoreChanged();
        QVERIFY(!clean.changedOnDisk());
        QCOMPARE(clean.description(), QString("second outside edit"));

        // Outside edit noticed only at save time (watcher not fired yet): still refused.
        SceneDoc late(Core::instance().readScene(s["id"].toString()));
        late.setName("Late");
        writeOutside("third outside edit");
        QVERIFY(!late.save());
        QVERIFY(late.changedOnDisk());
    }
};

QTEST_GUILESS_MAIN(StudioTests)
#include "studio_tests.moc"
