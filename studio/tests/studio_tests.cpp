// Unit tests for the Studio backend (no UI): Quick generation, size estimate,
// semantic diff, and SceneDoc editing rules (connect, undo/redo, save conflicts).
#include "AiAssistant.h"
#include "AiSpec.h"
#include "Core.h"
#include "Estimate.h"
#include "JsonDiff.h"
#include "LocalCommand.h"
#include <QLocalServer>
#include "QuickGen.h"
#include "SceneDoc.h"
#include "SelfCheck.h"
#include "Studio.h"
#include "UpdateCheck.h"
#include "Updater.h"

#include <QElapsedTimer>
#include <QSet>
#include <QSettings>
#include <QUuid>
#include <QDir>
#include <QTcpServer>
#include <QTcpSocket>

#include <windows.h>
#include <bcrypt.h>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace studio;

namespace {

// Test signing key (Windows CNG), producing the same format as scripts\release\publish-update.ps1.
class Signer {
public:
    Signer() {
        BCryptOpenAlgorithmProvider(&alg_, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
        BCryptGenerateKeyPair(alg_, &key_, 256, 0);
        BCryptFinalizeKeyPair(key_, 0);
    }
    ~Signer() {
        BCryptDestroyKey(key_);
        BCryptCloseAlgorithmProvider(alg_, 0);
    }
    QByteArray publicKey() const {  // base64 of raw X||Y
        QByteArray blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64, '\0');
        ULONG n = 0;
        BCryptExportKey(key_, nullptr, BCRYPT_ECCPUBLIC_BLOB, (PUCHAR)blob.data(), (ULONG)blob.size(), &n, 0);
        return blob.mid(sizeof(BCRYPT_ECCKEY_BLOB), 64).toBase64();
    }
    QByteArray sign(const QByteArray& msg) const {  // base64 of P1363 r||s
        QByteArray digest = sha256(msg), sig(64, '\0');
        ULONG n = 0;
        BCryptSignHash(key_, nullptr, (PUCHAR)digest.data(), 32, (PUCHAR)sig.data(), 64, &n, 0);
        return sig.toBase64();
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
};

// Minimal HTTP/1.0 file server on 127.0.0.1 for the updater test.
class FileServer : public QTcpServer {
public:
    QHash<QString, QByteArray> files;
    FileServer() {
        listen(QHostAddress::LocalHost, 0);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    QByteArray req = s->readAll();
                    QString path = QString::fromLatin1(req.split(' ').value(1));
                    if (files.contains(path)) {
                        const QByteArray& b = files[path];
                        s->write("HTTP/1.0 200 OK\r\nContent-Length: " + QByteArray::number(b.size()) + "\r\n\r\n");
                        s->write(b);
                    } else {
                        s->write("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n");
                    }
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    quint16 port() const { return serverPort(); }
};

// HTTP/1.0 stand-in for the online AI services: reads the whole request (headers and
// body), then answers each path with a fixed status and body.
class AiServer : public QTcpServer {
public:
    QHash<QString, QPair<int, QByteArray>> replies;
    QHash<QString, QPair<int, QByteArray>> byModel;  // takes precedence over the path's reply
    QSet<QString> silent;                            // paths that never answer
    QHash<QString, int> hits;
    QList<QByteArray> requests;
    AiServer() {
        listen(QHostAddress::LocalHost, 0);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                auto* buf = new QByteArray;
                connect(s, &QTcpSocket::readyRead, s, [this, s, buf] {
                    buf->append(s->readAll());
                    const qsizetype end = buf->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray head = buf->left(end).toLower();
                    const qsizetype cl = head.indexOf("content-length:");
                    const int length = cl < 0 ? 0 : head.mid(cl + 15, head.indexOf("\r\n", cl) - cl - 15).trimmed().toInt();
                    if (buf->size() < end + 4 + length) return;
                    requests << *buf;
                    const QString path = QString::fromLatin1(buf->split(' ').value(1));
                    ++hits[path];
                    if (silent.contains(path)) return;
                    const QString model = QJsonDocument::fromJson(buf->mid(end + 4)).object()["model"].toString();
                    const auto r = byModel.value(model, replies.value(path, {404, QByteArray()}));
                    s->write("HTTP/1.0 " + QByteArray::number(r.first) + " X\r\nContent-Type: application/json\r\nContent-Length: " +
                             QByteArray::number(r.second.size()) + "\r\n\r\n" + r.second);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, [s, buf] { delete buf; s->deleteLater(); });
            }
        });
    }
    QUrl url(const QString& path) const { return QUrl(QString("http://127.0.0.1:%1%2").arg(serverPort()).arg(path)); }
    static QByteArray chat(const QJsonObject& content) {
        const QString text = QString::fromUtf8(QJsonDocument(content).toJson(QJsonDocument::Compact));
        return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"role", "assistant"}, {"content", text}}}}}}})
            .toJson(QJsonDocument::Compact);
    }
};

}  // namespace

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

// Same shape, and every number an integer where the other is (48000 vs 48000.0 compare equal).
static bool sameNumberTypes(const QJsonValue& a, const QJsonValue& b) {
    if (a.type() != b.type()) return false;
    if (a.isDouble()) return a.toVariant().typeId() == b.toVariant().typeId();
    if (a.isArray()) {
        const QJsonArray x = a.toArray(), y = b.toArray();
        if (x.size() != y.size()) return false;
        for (int i = 0; i < x.size(); ++i)
            if (!sameNumberTypes(x[i], y[i])) return false;
    }
    if (a.isObject()) {
        const QJsonObject x = a.toObject(), y = b.toObject();
        for (auto it = x.begin(); it != x.end(); ++it)
            if (!sameNumberTypes(it.value(), y[it.key()])) return false;
    }
    return true;
}

class StudioTests : public QObject {
    Q_OBJECT
    QTemporaryDir store_;
    QTemporaryDir updates_;
    QSet<QString> allEncoders_{"hevc_nvenc", "h264_nvenc", "av1_nvenc", "libx264", "libx265", "aac", "libopus", "flac", "prores_ks", "pcm_s24le", "libmp3lame"};
    QSet<QString> cpuOnly_{"libx264", "libx265", "aac", "libopus", "flac", "prores_ks", "pcm_s24le", "libmp3lame"};

private slots:
    void initTestCase() {
        QVERIFY(store_.isValid());
        // Exercise real settings without depending on registry permissions or previous runs.
        QCoreApplication::setOrganizationName("Reflekt Tests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, store_.path());
        qputenv("REFLEKT_STORE_DIR", store_.path().toUtf8());
        // The updater's switches and downloads stay out of the user's own (registry, %TEMP%).
        QVERIFY(updates_.isValid());
        Updater::settingsFile = updates_.filePath("updates.ini");
        Updater::downloadDir = updates_.filePath("downloads");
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
                if (o["severity"].toString() == "error" && o["code"].toString() != "E_ENCODER_UNAVAILABLE")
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

    // ---------------- schema v1 round trip ----------------
    // Every shipped preset: opening it changes nothing, an edit undone changes nothing, and
    // what Studio saves is what the plug-in's core reads back: same values, same number
    // types (the core tells 48000 from 48000.0), same verdict, same hints for the plug-in.
    void presetsRoundTripThroughStudio() {
        const QStringList files = QDir(QStringLiteral(REFLEKT_SOURCE_LIBRARY)).entryList({"*.json"}, QDir::Files);
        QVERIFY(files.size() >= 10);
        const QSet<QString> bookkeeping{"revision", "modifiedAt", "createdWith"};  // stamped by every save
        for (const QString& file : files) {
            const QJsonObject original = loadLibrary(file);
            QVERIFY2(!original.isEmpty(), qPrintable(file));
            QCOMPARE(original["schemaVersion"].toInt(), 1);

            SceneDoc opened(original);
            QVERIFY2(opened.document() == original, qPrintable(file + ": changed by opening"));
            QVERIFY2(!opened.dirty() && !opened.readOnly(), qPrintable(file));
            QVERIFY2(QJsonDocument::fromJson(opened.jsonText().toUtf8()).object() == original, qPrintable(file + ": JSON text differs"));

            const QString firstNode = original["nodes"].toArray().first().toObject()["id"].toString();
            opened.setNodeLabel(firstNode, "renamed");
            QVERIFY(opened.dirty());
            opened.undo();
            QVERIFY2(opened.document() == original, qPrintable(file + ": undo didn't restore it"));

            QJsonObject mine = original;
            mine["id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
            mine["revision"] = 0;
            qint64 rev = 0;
            QString err;
            QVERIFY2(Core::instance().saveScene(mine, 0, &rev, &err), qPrintable(file + ": " + err));
            SceneDoc doc(Core::instance().readScene(mine["id"].toString()));
            doc.setDescription(mine["description"].toString() + " (edited)");
            QVERIFY2(doc.save(), qPrintable(file + ": " + doc.saveError()));
            const QJsonObject stored = Core::instance().readScene(mine["id"].toString());
            QJsonObject expect = mine;
            expect["description"] = mine["description"].toString() + " (edited)";
            for (const QString& key : expect.keys()) {
                if (bookkeeping.contains(key)) continue;
                QVERIFY2(stored[key] == expect[key], qPrintable(file + ": '" + key + "' changed on the way through Studio"));
                QVERIFY2(sameNumberTypes(stored[key], expect[key]), qPrintable(file + ": a number in '" + key + "' changed type"));
            }
            for (const QString& key : stored.keys())
                QVERIFY2(expect.contains(key) || bookkeeping.contains(key), qPrintable(file + ": Studio added '" + key + "'"));

            const Validation before = Core::instance().validate(expect), after = Core::instance().validate(stored);
            QVERIFY2(after.parsed, qPrintable(file + ": " + after.parseError));
            QCOMPARE(after.findings, before.findings);
            QCOMPARE(after.hints, before.hints);  // what the plug-in derives: frame format, depth, HDR
            QCOMPARE(after.extension, before.extension);
        }
    }
    void unknownFieldsSurviveEditing() {
        // A newer build, or a hand edit, may add fields this one doesn't know: editing must keep them.
        QJsonObject s = loadLibrary("youtube-1080p60-nvenc-hevc.json");
        s["x-studio-note"] = QJsonObject{{"keep", true}};
        QJsonArray nodes = s["nodes"].toArray();
        QJsonObject n0 = nodes[0].toObject(), data = n0["data"].toObject();
        data["futureField"] = 42;
        n0["data"] = data;
        nodes[0] = n0;
        s["nodes"] = nodes;
        SceneDoc d(s);
        d.setNodeSub("venc", "options", "cq", "21");
        d.setName("Renamed");
        QCOMPARE(d.document()["x-studio-note"].toObject()["keep"].toBool(), true);
        QCOMPARE(d.document()["nodes"].toArray()[0].toObject()["data"].toObject()["futureField"].toInt(), 42);
    }
    void ffmpegArgsMirrorTheScene() {
        SceneDoc d(loadLibrary("youtube-1080p60-nvenc-hevc.json"));
        const QString v = d.ffmpegArgs("venc");
        QVERIFY2(v.startsWith("-c:v hevc_nvenc -pix_fmt p010le"), qPrintable(v));
        for (const char* part : {"-maxrate 40M", "-bufsize 80M", "-g 120", "-bf 3", "-preset p6", "-cq 19", "-profile main10"})
            QVERIFY2(v.contains(part), qPrintable(QString("%1 missing in: %2").arg(part, v)));
        QVERIFY2(!v.contains("-b:v"), qPrintable(v));  // the scene sets no bitrate
        QVERIFY2(d.ffmpegArgs("aenc").startsWith("-c:a aac"), qPrintable(d.ffmpegArgs("aenc")));
        QVERIFY2(d.ffmpegArgs("mux").startsWith("-f mp4"), qPrintable(d.ffmpegArgs("mux")));
        QCOMPARE(d.ffmpegArgs("vin"), QString());
        // Values with spaces or quotes stay one argument.
        d.setNodeSub("venc", "options", "x265-params", "aq-mode=3 psy=\"1\"");
        QVERIFY2(d.ffmpegArgs("venc").contains("-x265-params \"aq-mode=3 psy=\\\"1\\\"\""), qPrintable(d.ffmpegArgs("venc")));
        // The preview follows edits.
        d.setNodeSub("venc", "global", "bitrate", "12M");
        QVERIFY(d.ffmpegArgs("venc").contains("-b:v 12M"));
    }
    void importIdsTheStoreCanTake() {
        // Scenes written by other tools may carry an uppercase UUID: kept, in the store's form.
        QCOMPARE(Studio::storeIdFor("ABCDEF01-2345-4678-9ABC-DEF012345678"), QString("abcdef01-2345-4678-9abc-def012345678"));
        QCOMPARE(Studio::storeIdFor("abcdef01-2345-4678-9abc-def012345678"), QString("abcdef01-2345-4678-9abc-def012345678"));
        // Anything else would be refused by the store (or name a file outside it): a new id.
        QVERIFY(Studio::storeIdFor("").isEmpty());
        QVERIFY(Studio::storeIdFor("my-scene").isEmpty());
        QVERIFY(Studio::storeIdFor("../../abcdef01-2345-4678-9abc-def012345678").isEmpty());
        QVERIFY(Studio::storeIdFor("{abcdef01-2345-4678-9abc-def012345678}").isEmpty());
        QVERIFY(Studio::storeIdFor("00000000-0000-0000-0000-000000000000").isEmpty());
        // And the store does take what it returns.
        QJsonObject s{{"schemaVersion", 1}, {"id", Studio::storeIdFor("ABCDEF01-2345-4678-9ABC-DEF0123456AA")}, {"name", "Imported"},
                      {"revision", 1}, {"nodes", QJsonArray()}, {"links", QJsonArray()}};
        QString err;
        QVERIFY2(Core::instance().saveScene(s, 0, nullptr, &err), qPrintable(err));
    }
    // ---------------- Updates ----------------
    void updateVersionsAndUrls() {
        QCOMPARE(compareVersions("0.2.0", "0.1.9"), 1);
        QCOMPARE(compareVersions("0.10.0", "0.9.3"), 1);
        QCOMPARE(compareVersions("1.0", "1.0.0"), 0);
        QCOMPARE(compareVersions("0.2.0", "0.2.1"), -1);
        QVERIFY(allowedUrl(QUrl("https://updates.example.com/r/latest.json")));
        QVERIFY(allowedUrl(QUrl("http://127.0.0.1:8080/latest.json")));
        QVERIFY(!allowedUrl(QUrl("http://updates.example.com/latest.json")));
        QVERIFY(!allowedUrl(QUrl("ftp://x/latest.json")));
        const QByteArray plainHttp = QJsonDocument(QJsonObject{{"version", "1.0"}, {"url", "http://evil.example/setup.exe"},
                                                               {"sha256", QString(64, '0')}}).toJson();
        QVERIFY(!parseManifest(plainHttp).valid);
    }
    void updateSignatures() {
        Signer good, other;
        QByteArray msg = "{\"version\":\"9.9.9\"}";
        QByteArray sig = good.sign(msg);
        QString err;
        QVERIFY2(verifySignature(msg, sig, good.publicKey(), &err), qPrintable(err));
        QByteArray tampered = msg;
        tampered[3] = 'X';
        QVERIFY(!verifySignature(tampered, sig, good.publicKey(), &err));
        QVERIFY(!verifySignature(msg, sig, other.publicKey(), &err));   // someone else's key
        QVERIFY(!verifySignature(msg, "", good.publicKey(), &err));     // unsigned
    }
    // Interop with the real release scripts (.NET ECDsa): run by scripts\release\test-signing.ps1,
    // which sets RK_INTEROP_DIR (output of publish-update.ps1) and RK_INTEROP_PUBKEY.
    void updateSignedByReleaseScript() {
        const QString dir = qEnvironmentVariable("RK_INTEROP_DIR");
        if (dir.isEmpty()) QSKIP("run scripts\\release\\test-signing.ps1 for this check");
        QFile m(dir + "/latest.json"), s(dir + "/latest.json.sig");
        QVERIFY(m.open(QIODevice::ReadOnly) && s.open(QIODevice::ReadOnly));
        const QByteArray manifest = m.readAll(), sig = s.readAll(), pub = qgetenv("RK_INTEROP_PUBKEY");
        QString err;
        QVERIFY2(verifySignature(manifest, sig, pub, &err), qPrintable(err));
        UpdateManifest um = parseManifest(manifest);
        QVERIFY2(um.valid, qPrintable(um.error));
        QByteArray tampered = manifest;
        tampered.replace("\"notes\":\"", "\"notes\":\"!");
        QVERIFY(!verifySignature(tampered, sig, pub, &err));
    }
    // Full flow against a local web server: signed manifest -> "available" -> download ->
    // checksum verified. Then a manifest signed by another key, and a swapped installer.
    void updateEndToEnd() {
        Signer key, impostor;
        FileServer server;
        const QByteArray setup = QByteArray(300000, 'R') + "installer";
        server.files["/Reflekt-99.0.0-setup.exe"] = setup;
        const QString base = QString("http://127.0.0.1:%1").arg(server.port());
        auto publish = [&](Signer& s, const QByteArray& setupBody) {
            QByteArray m = QJsonDocument(QJsonObject{{"version", "99.0.0"}, {"notes", "Faster."},
                                                     {"url", base + "/Reflekt-99.0.0-setup.exe"},
                                                     {"sha256", QString(sha256(setupBody).toHex())}, {"size", setupBody.size()}})
                               .toJson(QJsonDocument::Compact);
            server.files["/latest.json"] = m;
            server.files["/latest.json.sig"] = s.sign(m);
        };

        publish(key, setup);
        Updater u("studio", nullptr, base + "/latest.json", key.publicKey());
        u.hostRunning = [] { return false; };
        u.otherAppsRunning = [] { return QStringList(); };
        QString launched, args;
        u.launchHook = [&](const QString& p, const QString& a) { launched = p; args = a; };
        u.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(u.state(), QString("available"), 10000);  // a build folder only offers it
        QCOMPARE(u.latestVersion(), QString("99.0.0"));
        QCOMPARE(u.notes(), QString("Faster."));
        QVERIFY(!u.finish());  // nobody asked for it
        QSignalSpy quit(&u, &Updater::quitRequested);
        u.install();
        QTRY_COMPARE_WITH_TIMEOUT(quit.count(), 1, 10000);  // downloaded and checked: the app closes...
        QCOMPARE(u.state(), QString("ready"));
        QVERIFY(launched.isEmpty());
        QVERIFY(u.finish());  // ...and then the installer starts, and reopens it
        QVERIFY2(args.contains("/VERYSILENT") && args.contains("/RESTARTAPP=studio"), qPrintable(args));
        QFile f(launched);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), setup);
        f.close();
        QVERIFY(QFile::remove(launched));

        // A manifest signed by anyone else is ignored.
        publish(impostor, setup);
        Updater u2("studio", nullptr, base + "/latest.json", key.publicKey());
        u2.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(u2.state(), QString("error"), 10000);
        QVERIFY(u2.latestVersion().isEmpty());

        // A swapped installer (checksum mismatch) is deleted, never started.
        publish(key, setup);
        server.files["/Reflekt-99.0.0-setup.exe"] = QByteArray(300000, 'E') + "vil";
        Updater u3("studio", nullptr, base + "/latest.json", key.publicKey());
        u3.hostRunning = [] { return false; };
        u3.otherAppsRunning = [] { return QStringList(); };
        bool started = false;
        u3.launchHook = [&](const QString&, const QString&) { started = true; };
        u3.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(u3.state(), QString("available"), 10000);
        u3.install();
        QTRY_COMPARE_WITH_TIMEOUT(u3.state(), QString("error"), 10000);
        QVERIFY(!u3.finish());
        QVERIFY(!started);
        QVERIFY(u3.error().contains("checksum"));
        QVERIFY(QDir(Updater::downloadDir).entryList({"*.exe", "*.part"}, QDir::Files).isEmpty());

        // While Premiere/AME run, installing is refused with a clear reason.
        Updater u4("studio", nullptr, base + "/latest.json", key.publicKey());
        u4.hostRunning = [] { return true; };
        u4.otherAppsRunning = [] { return QStringList(); };
        publish(key, setup);
        u4.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(u4.state(), QString("available"), 10000);
        u4.install();
        QCOMPARE(u4.state(), QString("available"));
        QVERIFY(u4.error().contains("Premiere"));
    }
    // Automatic installs (installed copies): a check downloads in the background, and the
    // installer runs once the app has closed, without reopening it; never while another Reflekt
    // app runs, nor from a build folder, nor a file changed since it was checked.
    // Automatic checks run hourly; a missing, unreadable or future lastChecked makes one due now.
    void updateCheckIsDueHourly() {
        const QDateTime now = QDateTime::fromString("2026-12-13T12:00:00", Qt::ISODate);
        auto ago = [&](int minutes) { return now.addSecs(-60 * minutes).toString(Qt::ISODate); };
        QVERIFY(Updater::checkDue({}, now));
        QVERIFY(Updater::checkDue("not a time", now));
        QVERIFY(!Updater::checkDue(ago(0), now));
        QVERIFY(!Updater::checkDue(ago(59), now));
        QVERIFY(Updater::checkDue(ago(60), now));
        QVERIFY(Updater::checkDue(ago(24 * 60), now));
        QVERIFY(Updater::checkDue(ago(-90), now));  // the clock moved back
        QVERIFY(Updater::kTickMinutes < Updater::kCheckEveryMinutes);
    }
    // A background check never shows "Checking…" and, when it fails, keeps what the last check
    // found; Check now shows the failure. A new version found in the background shows up.
    void updateBackgroundChecksStayQuiet() {
        Signer key;
        FileServer server;
        const QString base = QString("http://127.0.0.1:%1").arg(server.port());
        auto publish = [&](const QString& version) {
            const QByteArray setup = QByteArray(1000, 'R') + version.toLatin1();
            QByteArray m = QJsonDocument(QJsonObject{{"version", version}, {"notes", "Notes."},
                                                     {"url", base + "/Reflekt-" + version + "-setup.exe"},
                                                     {"sha256", QString(sha256(setup).toHex())}, {"size", setup.size()}})
                               .toJson(QJsonDocument::Compact);
            server.files["/latest.json"] = m;
            server.files["/latest.json.sig"] = key.sign(m);
        };
        publish("0.0.1");  // older than this build
        Updater u("studio", nullptr, base + "/latest.json", key.publicKey());
        u.stopAutomaticChecks();
        QStringList states;
        connect(&u, &Updater::changed, this, [&] { if (states.isEmpty() || states.last() != u.state()) states << u.state(); });

        u.backgroundCheck();
        QTRY_COMPARE_WITH_TIMEOUT(u.state(), QString("upToDate"), 10000);
        QVERIFY(Updater::checkDue(u.lastChecked(), QDateTime::currentDateTime().addSecs(3600)));
        QVERIFY(!Updater::checkDue(u.lastChecked(), QDateTime::currentDateTime()));

        // A release published mid-day: the next background check finds it.
        publish("99.1.0");
        u.backgroundCheck();
        QTRY_COMPARE_WITH_TIMEOUT(u.state(), QString("available"), 10000);
        QCOMPARE(u.latestVersion(), QString("99.1.0"));

        // Offline for a moment: the Update button stays.
        server.files.remove("/latest.json");
        QSignalSpy done(&u, &Updater::changed);
        u.backgroundCheck();
        QTRY_VERIFY_WITH_TIMEOUT(done.count() > 0, 10000);  // a quiet check signals only its result
        QCOMPARE(u.state(), QString("available"));
        QCOMPARE(u.latestVersion(), QString("99.1.0"));
        QVERIFY2(!states.contains("checking") && !states.contains("error"), qPrintable(states.join(' ')));

        // Check now says so.
        u.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(u.state(), QString("error"), 10000);
        QVERIFY(states.contains("checking"));
    }
    void updateInstallsWhenTheAppCloses() {
        Signer key;
        FileServer server;
        const QByteArray setup = QByteArray(200000, 'S') + "installer";
        const QString base = QString("http://127.0.0.1:%1").arg(server.port());
        server.files["/Reflekt-99.1.0-setup.exe"] = setup;
        const QByteArray m = QJsonDocument(QJsonObject{{"version", "99.1.0"}, {"notes", "Automatic."},
                                                       {"url", base + "/Reflekt-99.1.0-setup.exe"},
                                                       {"sha256", QString(sha256(setup).toHex())}, {"size", setup.size()}})
                                 .toJson(QJsonDocument::Compact);
        server.files["/latest.json"] = m;
        server.files["/latest.json.sig"] = key.sign(m);
        QStringList others;
        QString launched, args;
        int launches = 0;
        auto make = [&](bool installed) {
            auto u = std::make_unique<Updater>("transcode", nullptr, base + "/latest.json", key.publicKey());
            u->hostRunning = [] { return false; };
            u->otherAppsRunning = [&] { return others; };
            u->launchHook = [&](const QString& p, const QString& a) { launched = p; args = a; ++launches; };
            u->setInstalledCopy(installed);
            return u;
        };

        auto a = make(true);
        a->setAutoCheck(true);
        a->setAutoInstall(true);
        QVERIFY(a->autoInstallActive());
        QSignalSpy quit(a.get(), &Updater::quitRequested);
        a->checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(a->state(), QString("ready"), 10000);  // no click needed
        QCOMPARE(quit.count(), 0);                                         // and the app keeps running
        others = {"Reflekt Studio"};
        QVERIFY(!a->finish());  // Studio still open: a later close installs it
        others.clear();
        QVERIFY(a->finish());
        QCOMPARE(launches, 1);
        QVERIFY2(args.contains("/VERYSILENT") && !args.contains("/RESTARTAPP"), qPrintable(args));
        QFile f(launched);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), setup);
        f.close();
        // Changed on disk after the check: not run, and deleted.
        QVERIFY(f.open(QIODevice::Append));
        f.write("x");
        f.close();
        QVERIFY(!a->finish());
        QCOMPARE(launches, 1);
        QVERIFY(!QFile::exists(launched));

        // Automatic installs off: a check only offers it, and closing installs nothing.
        a->setAutoInstall(false);
        auto b = make(true);
        b->checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(b->state(), QString("available"), 10000);
        QVERIFY(!b->finish());
        others = {"Reflekt Studio"};  // Update clicked while Studio runs: refused, with the reason
        b->install();
        QCOMPARE(b->state(), QString("available"));
        QVERIFY2(b->error().contains("Reflekt Studio"), qPrintable(b->error()));
        others.clear();
        QSignalSpy quitB(b.get(), &Updater::quitRequested);
        b->install();
        QTRY_COMPARE_WITH_TIMEOUT(quitB.count(), 1, 10000);
        QVERIFY(b->finish());
        QCOMPARE(launches, 2);
        QVERIFY2(args.contains("/RESTARTAPP=transcode"), qPrintable(args));

        // A build folder offers updates but never installs them by itself.
        a->setAutoInstall(true);
        auto c = make(false);
        QVERIFY(!c->autoInstallActive());
        c->checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(c->state(), QString("available"), 10000);
        QVERIFY(!c->finish());
        QCOMPARE(launches, 2);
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

    // ---------------- Quick: audio and other GPU vendors ----------------
    static bool structurallyValid(QJsonObject scene, const QString& what) {
        scene["schemaVersion"] = 1;
        scene["id"] = "00000000-0000-4000-8000-0000000000ab";
        scene["name"] = what;
        Validation v = Core::instance().validate(scene);
        if (!v.parsed) { qWarning("%s: %s", qPrintable(what), qPrintable(v.parseError)); return false; }
        for (const auto& f : v.findings) {
            QJsonObject o = f.toObject();
            // GPU encoders may not run on the test machine; only structural errors count.
            if (o["severity"].toString() == "error" && o["code"].toString() != "E_ENCODER_UNAVAILABLE") {
                qWarning("%s: %s", qPrintable(what), qPrintable(o["message"].toString()));
                return false;
            }
        }
        return true;
    }
    void quickAudioLevels() {
        for (const QString& p : quickPlatforms())
            for (const QString a : {"auto", "standard", "high", "lossless"}) {
                QuickSettings s; s.platform = p; s.audio = a;
                const QuickResult r = generateQuick(s, allEncoders_);
                QVERIFY2(structurallyValid(r.scene, p + "/" + a), qPrintable(p + "/" + a));
                const QJsonObject aenc = firstOfType(r.scene, "encoder", "audio")["data"].toObject();
                if (p == "master-intermediate" || p == "audio-master") continue;  // always lossless
                if (a == "lossless") QCOMPARE(aenc["encoder"].toString(), QString(p == "gameplay-archive" ? "flac" : "alac"));
                if (a == "high") QCOMPARE(aenc["global"].toObject()["bitrate"].toString(), QString("320k"));
                if (a == "standard") QCOMPARE(aenc["global"].toObject()["bitrate"].toString(), QString("160k"));
            }
        QuickSettings yt;  // auto keeps today's YouTube audio
        QCOMPARE(firstOfType(generateQuick(yt, allEncoders_).scene, "encoder", "audio")["data"].toObject()["global"].toObject()["bitrate"].toString(), QString("320k"));
    }
    void quickPicksAmdAndIntel() {
        const QSet<QString> amd = cpuOnly_ + QSet<QString>{"hevc_amf", "h264_amf"};
        const QSet<QString> intel = cpuOnly_ + QSet<QString>{"hevc_qsv", "h264_qsv"};
        for (const QString& p : quickPlatforms()) {
            QuickSettings s; s.platform = p;
            const QuickResult ra = generateQuick(s, amd), ri = generateQuick(s, intel);
            QVERIFY2(structurallyValid(ra.scene, p + "/amf"), qPrintable(p));
            QVERIFY2(structurallyValid(ri.scene, p + "/qsv"), qPrintable(p));
            if (p == "master-intermediate" || p == "audio-master") continue;
            QVERIFY(firstOfType(ra.scene, "encoder", "video")["data"].toObject()["encoder"].toString().endsWith("_amf"));
            QVERIFY(firstOfType(ri.scene, "encoder", "video")["data"].toObject()["encoder"].toString().endsWith("_qsv"));
        }
        QuickSettings cpu; cpu.preferHardware = false;
        QCOMPARE(firstOfType(generateQuick(cpu, amd).scene, "encoder", "video")["data"].toObject()["encoder"].toString(), QString("libx265"));
    }
    void quickSettingsAreClamped() {
        const QuickSettings s = QuickSettings::fromJson({{"platform", "myspace"}, {"quality", 150}, {"speedVsSize", -4}, {"hdr", "dolby"}, {"audio", "loud"}});
        QCOMPARE(s.platform, QString("youtube"));
        QCOMPARE(s.quality, 100);
        QCOMPARE(s.speedVsSize, 0);
        QCOMPARE(s.hdr, QString("off"));
        QCOMPARE(s.audio, QString("auto"));
        const QuickSettings c = QuickSettings::fromJson({{"codec", "vp9"}, {"resolution", 999}, {"fps", 120}, {"container", "avi"}, {"videoMbps", 5000}});
        QCOMPARE(c.codec, QString("auto"));
        QCOMPARE(c.resolution, 0);
        QCOMPARE(c.fps, 0);
        QCOMPARE(c.container, QString("auto"));
        QCOMPARE(c.videoMbps, 200);
    }
    // Custom presets: every format on every vendor, with size, frame rate, file type and bitrate.
    void quickCustomPresets() {
        const QSet<QString> sw = cpuOnly_ + QSet<QString>{"libsvtav1"};
        const QList<QPair<QString, QSet<QString>>> machines{
            {"nvenc", sw + QSet<QString>{"hevc_nvenc", "h264_nvenc", "av1_nvenc"}}, {"amf", sw + QSet<QString>{"hevc_amf", "h264_amf", "av1_amf"}},
            {"qsv", sw + QSet<QString>{"hevc_qsv", "h264_qsv", "av1_qsv"}}, {"cpu", sw}};
        for (const auto& [vendor, have] : machines)
            for (const QString codec : {"auto", "h264", "hevc", "av1", "prores"})
                for (const QString container : {"auto", "mp4", "mkv", "mov"})
                    for (const QString p : {"youtube", "discord", "vertical-shorts"}) {
                        QuickSettings s; s.platform = p; s.codec = codec; s.container = container;
                        s.resolution = 1440; s.fps = 30; s.videoMbps = codec == "hevc" ? 12 : 0;
                        const QString what = vendor + "/" + codec + "/" + container + "/" + p;
                        const QuickResult r = generateQuick(s, have);
                        QVERIFY2(structurallyValid(r.scene, what), qPrintable(what));
                        const QString enc = firstOfType(r.scene, "encoder", "video")["data"].toObject()["encoder"].toString();
                        if (codec == "av1") QVERIFY2(enc.startsWith("av1_") || enc == "libsvtav1", qPrintable(what + " " + enc));
                        if (codec == "prores") QCOMPARE(firstOfType(r.scene, "muxer", "")["data"].toObject()["format"].toString(), QString(container == "mkv" ? "matroska" : "mov"));
                        if (vendor != "cpu" && codec != "prores") QVERIFY2(enc.endsWith("_" + vendor), qPrintable(what + " " + enc));
                    }
        // Size, frame rate and bitrate land in the graph and in the estimate.
        QuickSettings s; s.resolution = 720; s.fps = 30; s.videoMbps = 8;
        const QJsonObject scene = generateQuick(s, allEncoders_).scene;
        QString h, fps;
        for (const auto& n : scene["nodes"].toArray()) {
            const QJsonObject d = n.toObject()["data"].toObject();
            if (d["filter"] == "scale") h = d["options"].toObject()["h"].toString();
            if (d["filter"] == "fps") fps = d["options"].toObject()["fps"].toString();
        }
        QCOMPARE(h, QString("720"));
        QCOMPARE(fps, QString("30"));
        const QJsonObject venc = firstOfType(scene, "encoder", "video")["data"].toObject();
        QCOMPARE(venc["global"].toObject()["bitrate"].toString(), QString("8M"));
        QVERIFY(!venc["options"].toObject().contains("cq"));
        QVERIFY(estimateSize(scene).basis.contains("30 fps"));
        // No AV1 encoder at all: HEVC, with a note saying so.
        QuickSettings a; a.codec = "av1";
        const QuickResult noAv1 = generateQuick(a, cpuOnly_ - QSet<QString>{"libsvtav1"});
        QVERIFY(firstOfType(noAv1.scene, "encoder", "video")["data"].toObject()["encoder"].toString().contains("265"));
        QVERIFY(!noAv1.notes.isEmpty());
    }

    // A size limit is a ceiling: the core sets the encoder's rate ceiling from the export's length
    // when it starts, and constant quality stays on under it, so the file is never larger than
    // without the limit. Discord fits its free 10 MB upload limit unless told otherwise.
    void quickTargetSize() {
        QuickSettings d; d.platform = "discord";
        QCOMPARE(d.effectiveTargetMB(), 10);
        for (const QSet<QString>& have : {allEncoders_, cpuOnly_}) {
            QuickSettings s; s.platform = "youtube"; s.targetSizeMB = 25; s.videoMbps = 12;
            const QJsonObject venc = firstOfType(generateQuick(s, have).scene, "encoder", "video")["data"].toObject();
            QCOMPARE(venc["global"].toObject()["targetSizeMB"].toInt(), 25);
            QVERIFY(!venc["global"].toObject().contains("bitrate"));
            QVERIFY(!venc["global"].toObject().contains("maxrate"));
            const QJsonObject o = venc["options"].toObject();
            QVERIFY2(o.contains("cq") || o.contains("crf"), qPrintable(venc["encoder"].toString()));  // capped quality
        }
        // Discord's own bitrate gives way to quality under its 10 MB ceiling.
        const QJsonObject dv = firstOfType(generateQuick(d, allEncoders_).scene, "encoder", "video")["data"].toObject();
        QVERIFY(dv["options"].toObject().contains("cq"));
        QVERIFY(!dv["global"].toObject().contains("bitrate"));
        // AMF's constant QP and QSV's ICQ have no ceiling: bitrate modes instead.
        QuickSettings big; big.platform = "youtube"; big.targetSizeMB = 50;
        const QJsonObject amf = firstOfType(generateQuick(big, cpuOnly_ + QSet<QString>{"hevc_amf"}).scene, "encoder", "video")["data"].toObject();
        QCOMPARE(amf["options"].toObject()["rc"].toString(), QString("vbr_peak"));
        for (const char* k : {"qp_i", "qp_p", "qp_b"}) QVERIFY2(!amf["options"].toObject().contains(k), k);
        const QJsonObject qsv = firstOfType(generateQuick(big, cpuOnly_ + QSet<QString>{"hevc_qsv"}).scene, "encoder", "video")["data"].toObject();
        QVERIFY(!qsv["options"].toObject().contains("global_quality"));
        QCOMPARE(qsv["global"].toObject()["targetSizeMB"].toInt(), 50);
        const QJsonObject discord = generateQuick(d, allEncoders_).scene;
        QCOMPARE(firstOfType(discord, "encoder", "video")["data"].toObject()["global"].toObject()["targetSizeMB"].toInt(), 10);
        QCOMPARE(estimateSize(discord).targetSizeMB, 10.0);
        QuickSettings off; off.platform = "discord"; off.targetSizeMB = 0;
        QVERIFY(!firstOfType(generateQuick(off, allEncoders_).scene, "encoder", "video")["data"].toObject()["global"].toObject().contains("targetSizeMB"));
        // -1 (the platform's default) is saved as null, 0 and sizes as numbers
        QVERIFY(d.toJson(false)["targetSizeMB"].isNull());
        QCOMPARE(QuickSettings::fromJson(off.toJson(false)).targetSizeMB, 0);
        QCOMPARE(QuickSettings::fromJson(QJsonObject{{"targetSizeMB", 99999}}).targetSizeMB, 4000);
        QCOMPARE(QuickSettings::fromJson(QJsonObject{{"targetSizeMB", QJsonValue::Null}}).targetSizeMB, -1);
        // SVT-AV1 won't take a max rate beside a bitrate: none in bitrate modes (fixed, Discord's, size target)
        for (const QString p : {"youtube", "discord"}) {
            QuickSettings av; av.platform = p; av.codec = "av1"; av.preferHardware = false; av.videoMbps = 8; av.targetSizeMB = 0;
            const QJsonObject g = firstOfType(generateQuick(av, cpuOnly_ + QSet<QString>{"libsvtav1"}).scene, "encoder", "video")["data"].toObject()["global"].toObject();
            QVERIFY2(g.contains("bitrate") && !g.contains("maxrate"), qPrintable(p));
        }
        // ProRes can't aim at a size: left out, with a note
        QuickSettings pr; pr.codec = "prores"; pr.targetSizeMB = 50;
        const QuickResult prr = generateQuick(pr, allEncoders_);
        QVERIFY(!firstOfType(prr.scene, "encoder", "video")["data"].toObject()["global"].toObject().contains("targetSizeMB"));
        QVERIFY(!prr.notes.isEmpty());
    }

    // Loudness: a loudnorm filter between the audio input and its encoder; masters keep the mix.
    void quickLoudness() {
        QuickSettings s; s.loudness = "podcast";
        const QJsonObject scene = generateQuick(s, allEncoders_).scene;
        QJsonObject loud;
        for (const auto& v : scene["nodes"].toArray())
            if (v.toObject()["data"].toObject()["filter"] == "loudnorm") loud = v.toObject();
        QVERIFY(!loud.isEmpty());
        QCOMPARE(loud["data"].toObject()["options"].toObject()["I"].toString(), QString("-16"));
        bool in = false, out = false;
        for (const auto& v : scene["links"].toArray()) {
            const QJsonObject l = v.toObject();
            if (l["from"].toObject()["node"] == "ain" && l["to"].toObject()["node"] == loud["id"]) in = true;
            if (l["from"].toObject()["node"] == loud["id"] && l["to"].toObject()["node"] == "aenc") out = true;
        }
        QVERIFY(in && out);
        QVERIFY(structurallyValid(scene, "loudness"));
        QCOMPARE(QuickSettings::fromJson(s.toJson(false)).loudness, QString("podcast"));
        QCOMPARE(QuickSettings::fromJson(QJsonObject{{"loudness", "deafening"}}).loudness, QString("off"));
        QuickSettings a; a.platform = "audio-master"; a.loudness = "broadcast";
        bool audioOnlyLoud = false;
        for (const auto& v : generateQuick(a, allEncoders_).scene["nodes"].toArray())
            if (v.toObject()["data"].toObject()["options"].toObject()["I"] == "-23") audioOnlyLoud = true;
        QVERIFY(audioOnlyLoud);
        QuickSettings m; m.platform = "master-intermediate"; m.loudness = "youtube";
        const QuickResult mr = generateQuick(m, allEncoders_);
        for (const auto& v : mr.scene["nodes"].toArray()) QVERIFY(v.toObject()["data"].toObject()["filter"] != "loudnorm");
        QVERIFY(!mr.notes.isEmpty());
        QuickSettings off;
        for (const auto& v : generateQuick(off, allEncoders_).scene["nodes"].toArray()) QVERIFY(v.toObject()["data"].toObject()["filter"] != "loudnorm");
    }

    // ---------------- Scene assistant ----------------
    void aiExtractJson() {
        QCOMPARE(extractJsonObject("```json\n{\"a\":1}\n```")["a"].toInt(), 1);
        QCOMPARE(extractJsonObject("Sure! {not json} then {\"a\":{\"b\":\"}{\"},\"c\":2} bye")["c"].toInt(), 2);
        QCOMPARE(extractJsonObject("{\"s\":\"brace } inside\"}")["s"].toString(), QString("brace } inside"));
        QVERIFY(extractJsonObject("no json here").isEmpty());
    }
    void aiParseReply() {
        AiReply a = parseReply(QString::fromUtf8(R"({"action":"apply","settings":{"platform":"Shorts","quality":"95","speedVsSize":250,"hdr":"HDR10","preferHardware":"yes","audio":"high"},"name":"   My   scene\u202e ","explanation":"ok"})"));
        QCOMPARE(a.kind, AiReply::Apply);
        QCOMPARE(a.settings.platform, QString("vertical-shorts"));
        QCOMPARE(a.settings.quality, 95);
        QCOMPARE(a.settings.speedVsSize, 100);
        QCOMPARE(a.settings.hdr, QString("pq"));
        QCOMPARE(a.settings.preferHardware, true);
        QCOMPARE(a.settings.audio, QString("high"));
        QCOMPARE(a.name, QString("My scene"));
        AiReply q = parseReply(R"({"action":"ask","question":"Music or speech?","options":["Music","Speech","Music","Both","Neither","Other"]})");
        QCOMPARE(q.kind, AiReply::Ask);
        QCOMPARE(q.options, QStringList({"Music", "Speech", "Both", "Neither"}));
        QCOMPARE(parseReply(R"({"action":"dance"})").kind, AiReply::Invalid);
        QCOMPARE(parseReply("I can't help with that.").kind, AiReply::Invalid);
        QCOMPARE(parseReply(R"({"action":"ask","question":""})").kind, AiReply::Invalid);
    }
    // The assistant designs custom presets: format, size, frame rate, file type and bitrate.
    void aiCustomPresetFields() {
        AiReply a = parseReply(QString::fromUtf8(R"({"action":"apply","settings":{"platform":"youtube","codec":"H.265","resolution":"4k","fps":"60fps","container":"Matroska","videoMbps":45},"name":"4K60"})"));
        QCOMPARE(a.settings.codec, QString("hevc"));
        QCOMPARE(a.settings.resolution, 2160);
        QCOMPARE(a.settings.fps, 60);
        QCOMPARE(a.settings.container, QString("mkv"));
        QCOMPARE(a.settings.videoMbps, 45);
        AiReply bad = parseReply(QString::fromUtf8(R"({"action":"apply","settings":{"codec":"vp9","resolution":1234,"fps":144,"container":"avi","videoMbps":-3}})"));
        QCOMPARE(bad.settings.codec, QString("auto"));
        QCOMPARE(bad.settings.resolution, 0);
        QCOMPARE(bad.settings.fps, 0);
        QCOMPARE(bad.settings.container, QString("auto"));
        QCOMPARE(bad.settings.videoMbps, 0);
        AiReply o = offlineRules("YouTube upload in 1440p at 30 fps with AV1, as an mkv, about 20 mbps", {"nvenc"});
        QCOMPARE(o.settings.codec, QString("av1"));
        QCOMPARE(o.settings.resolution, 1440);
        QCOMPARE(o.settings.fps, 30);
        QCOMPARE(o.settings.container, QString("mkv"));
        QCOMPARE(o.settings.videoMbps, 20);
        QVERIFY(o.explanation.contains("1440p"));
        QCOMPARE(replyToMap(o)["settings"].toMap()["resolution"].toInt(), 1440);
        QVERIFY(buildSystemPrompt("x").contains("\"codec\""));
    }
    void aiTargetSize() {
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"discord","targetSizeMB":25}})").settings.targetSizeMB, 25);
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"discord","targetSizeMB":null}})").settings.targetSizeMB, -1);
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"discord"}})").settings.targetSizeMB, -1);
        const QStringList nv{"nvenc"};
        QCOMPARE(offlineRules("clip for discord, it has to be under 25 MB", nv).settings.targetSizeMB, 25);
        QCOMPARE(offlineRules("discord clip, I have nitro", nv).settings.targetSizeMB, 0);
        QCOMPARE(offlineRules("youtube at 20 mbps", nv).settings.targetSizeMB, -1);
        QCOMPARE(offlineRules("youtube at 20 mb/s", nv).settings.targetSizeMB, -1);
        QVERIFY(offlineRules("fit it in 8mb", nv).explanation.contains("8 MB"));
        QCOMPARE(replyToMap(offlineRules("under 50 megabytes", nv))["settings"].toMap()["targetSizeMB"].toInt(), 50);
        QVERIFY(buildSystemPrompt("x").contains("targetSizeMB"));
    }
    void aiLoudness() {
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"youtube","loudness":"EBU"}})").settings.loudness, QString("broadcast"));
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"youtube","loudness":"podcast"}})").settings.loudness, QString("podcast"));
        QCOMPARE(parseReply(R"({"action":"apply","settings":{"platform":"youtube"}})").settings.loudness, QString("off"));
        const QStringList nv{"nvenc"};
        QCOMPARE(offlineRules("youtube video, normalize the audio", nv).settings.loudness, QString("youtube"));
        QCOMPARE(offlineRules("podcast episode with consistent volume", nv).settings.loudness, QString("podcast"));
        QCOMPARE(offlineRules("tv spot, EBU R128 loudness", nv).settings.loudness, QString("broadcast"));
        QCOMPARE(offlineRules("youtube 4k60 at 20 mbps", nv).settings.loudness, QString("off"));
        QVERIFY(offlineRules("normalize the audio for youtube", nv).explanation.contains("LUFS"));
        QCOMPARE(replyToMap(offlineRules("normalize loudness", nv))["settings"].toMap()["loudness"].toString(), QString("youtube"));
        QVERIFY(buildSystemPrompt("x").contains("loudness"));
    }
    void aiOfflineRules() {
        const QStringList nv{"nvenc"};
        AiReply r = offlineRules("I want it to be the smallest file size possible with the best compression without losing quality so it looks as good as it does raw on YouTube", nv);
        QCOMPARE(r.kind, AiReply::Apply);
        QCOMPARE(r.settings.platform, QString("youtube"));
        QVERIFY(r.settings.quality >= 90);
        QVERIFY(r.settings.speedVsSize >= 80);
        QVERIFY(r.settings.preferHardware);
        QVERIFY(r.explanation.contains("NVIDIA"));
        QCOMPARE(offlineRules(QString::fromUtf8("Discord'a atmak i\u00e7in k\u00fc\u00e7\u00fck bir klip"), nv).settings.platform, QString("discord"));
        QCOMPARE(offlineRules("sadece ses, podcast", nv).settings.platform, QString("audio-master"));
        QCOMPARE(offlineRules("oyun kaydimi arsivle, kayipsiz ses", nv).settings.platform, QString("gameplay-archive"));
        QCOMPARE(offlineRules("oyun kaydimi arsivle, kayipsiz ses", nv).settings.audio, QString("lossless"));
        QCOMPARE(offlineRules("A TikTok in HDR, fast", nv).settings.platform, QString("vertical-shorts"));
        QCOMPARE(offlineRules("A TikTok in HDR, fast", nv).settings.hdr, QString("pq"));
        QCOMPARE(offlineRules("YouTube but don't use the GPU", nv).settings.preferHardware, false);
        QCOMPARE(offlineRules("Twitch VOD archive", {}).settings.platform, QString("twitch-archive"));
        QVERIFY(offlineRules("YouTube", {}).explanation.contains("processor"));
    }
    void aiPromptHasHardwareOnly() {
        const QString hw = describeHardware({QVariantMap{{"name", "NVIDIA GeForce RTX 4070"}, {"vendor", "NVIDIA"}, {"vramMB", 12000}}}, allEncoders_);
        QVERIFY(hw.contains("RTX 4070"));
        QVERIFY(hw.contains("NVENC"));
        const QString prompt = buildSystemPrompt(hw);
        QVERIFY(prompt.contains(hw));
        QVERIFY(prompt.size() < 8000);
    }

    // Talks to the real free services; opt in with REFLEKT_AI_LIVE=1 (needs the internet). Every
    // link of the chain is asked alone and must answer, or refuse because its free limit is used up
    // (OVHcloud shares its anonymous capacity); at least one must answer correctly.
    void aiLiveProviders() {
        if (qEnvironmentVariable("REFLEKT_AI_LIVE") != "1") QSKIP("set REFLEKT_AI_LIVE=1 to call the real AI services");
        AiAssistant ai({}, allEncoders_, false);
        const QString text = "I want it to be the smallest file size possible with the best compression without losing quality so it looks as good as it does raw on YouTube";
        const auto chain = AiAssistant::chain();
        int answered = 0;
        for (int i = 0; i < chain.size(); ++i) {
            QElapsedTimer clock;
            clock.start();
            const AiAssistant::Round r = ai.askService(i, text, chain[i].timeoutMs);
            const QVariantMap settings = replyToMap(r.reply)["settings"].toMap();
            qInfo().noquote() << chain[i].provider << chain[i].model << QString("%1 s").arg(clock.elapsed() / 1000.0, 0, 'f', 1)
                              << (r.provider.isEmpty() ? r.errors.join("; ") : QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(settings)).toJson(QJsonDocument::Compact)));
            if (r.provider.isEmpty()) {
                QVERIFY2(r.errors.join(' ').contains("HTTP 429"), qPrintable(r.errors.join("; ")));
                continue;
            }
            if (r.reply.kind == AiReply::Ask) continue;  // a fair question for this request
            QCOMPARE(settings["platform"].toString(), QString("youtube"));
            QVERIFY2(settings["quality"].toInt() >= 85, qPrintable(settings["quality"].toString()));
            QVERIFY2(settings["speedVsSize"].toInt() >= 75, qPrintable(settings["speedVsSize"].toString()));
            ++answered;
        }
        QVERIFY(answered > 0);
    }

    void aiAssistantOnlineAndFallbacks() {
        QCoreApplication::setOrganizationName("Reflekt Tests");
        AiServer server;
        const QJsonObject apply{{"action", "apply"}, {"settings", QJsonObject{{"platform", "discord"}, {"quality", 60}, {"speedVsSize", 50}}},
                                {"name", "Clip"}, {"description", "Small clip."}, {"explanation", "Small for Discord."}};
        const QJsonObject ask{{"action", "ask"}, {"question", "Music or speech?"}, {"options", QJsonArray{"Music", "Speech"}}};
        server.replies["/o"] = {200, AiServer::chat(apply)};
        server.replies["/k"] = {200, AiServer::chat(ask)};
        const auto modelOf = [&](int request) {
            const QByteArray& raw = server.requests.at(request);
            return QJsonDocument::fromJson(raw.mid(raw.indexOf("\r\n\r\n") + 4)).object()["model"].toString();
        };

        AiAssistant ai({}, allEncoders_, false);
        ai.setEndpoints(server.url("/o"), server.url("/k"));
        ai.setOnlineEnabled(true);

        // The first service, OVHcloud's smartest model, answers.
        ai.ask("a small clip for my friends");
        QCOMPARE(ai.state(), QString("thinking"));
        QTRY_COMPARE_WITH_TIMEOUT(ai.state(), QString("done"), 10000);
        QCOMPARE(ai.provider(), QString("OVHcloud"));
        QCOMPARE(modelOf(0), QString("Qwen3.8-27B"));
        QCOMPARE(ai.result()["settings"].toMap()["platform"].toString(), QString("discord"));
        QVERIFY(!server.requests.last().toLower().contains("authorization"));

        // OVHcloud refuses (its free limit): Kilo's smartest free model asks a question.
        server.replies["/o"] = {429, R"({"message":"API rate limit exceeded"})"};
        ai.ask("something for later");
        QTRY_COMPARE_WITH_TIMEOUT(ai.state(), QString("question"), 10000);
        QCOMPARE(ai.provider(), QString("Kilo"));
        QCOMPARE(modelOf(int(server.requests.size()) - 1), QString("nvidia/nemotron-3.5-super-vl:free"));
        QVERIFY(server.requests.last().contains(R"("reasoning":{"effort":"low"})"));
        QCOMPARE(ai.options(), QStringList({"Music", "Speech"}));

        // Everything before the last link fails: the whole chain is tried in order.
        server.replies["/k"] = {200, R"({"choices":[{"message":{"content":null}}]})"};
        server.byModel["Mistral-Small-3.2-24B-Instruct-2506"] = {200, AiServer::chat(apply)};
        const int first = int(server.requests.size());
        ai.ask("again");
        QTRY_COMPARE_WITH_TIMEOUT(ai.state(), QString("done"), 10000);
        QCOMPARE(ai.provider(), QString("OVHcloud"));
        QStringList tried;
        for (int i = first; i < server.requests.size(); ++i) tried << modelOf(i);
        QCOMPARE(tried, QStringList({"Qwen3.8-27B", "nvidia/nemotron-3.5-super-vl:free", "openrouter/free", "Qwen3.6-27B",
                                     "Mistral-Small-3.2-24B-Instruct-2506"}));

        // All fail: the offline rules answer.
        server.byModel.clear();
        ai.ask("YouTube, best quality");
        QTRY_COMPARE_WITH_TIMEOUT(ai.state(), QString("done"), 10000);
        QCOMPARE(ai.provider(), QString("offline"));
        QCOMPARE(ai.result()["settings"].toMap()["platform"].toString(), QString("youtube"));

        // A service that never answers uses up the time budget: the rest are skipped, and the
        // offline rules answer when the budget ends, not after every service's own wait.
        server.silent << "/o";
        ai.setTimeBudgetMs(2500);
        const int beforeSilent = int(server.requests.size());
        QElapsedTimer clock;
        clock.start();
        ai.ask("YouTube again");
        QTRY_COMPARE_WITH_TIMEOUT(ai.state(), QString("done"), 10000);
        QCOMPARE(ai.provider(), QString("offline"));
        QCOMPARE(int(server.requests.size()) - beforeSilent, 1);
        QVERIFY2(clock.elapsed() < 6000, qPrintable(QString::number(clock.elapsed())));

        // Online AI off: offline right away, no request.
        const int before = int(server.requests.size());
        ai.setOnlineEnabled(false);
        ai.ask("Shorts");
        QCOMPARE(ai.state(), QString("done"));
        QCOMPARE(int(server.requests.size()), before);
        QSettings().remove("ai");
    }

    // ---------------- Self-test page ----------------
    // Follows reflekt-cli self-test --progress-json line by line.
    void selfCheckFollowsTheProgram() {
        SelfCheck sc;
        QSignalSpy finished(&sc, &SelfCheck::finished);
        sc.feedLine(R"j({"event":"plan","checks":[{"id":"a"},{"id":"b"},{"id":"c"}]})j");
        QCOMPARE(sc.total(), 3);
        sc.feedLine(R"j({"event":"start","id":"a","name":"H.264 (x264)"})j");
        QCOMPARE(sc.current(), QString("H.264 (x264)"));
        sc.feedLine(R"j({"event":"result","id":"a","group":"g","name":"H.264 (x264)","status":"pass","seconds":0.9,"detail":"ok"})j");
        sc.feedLine(R"j({"event":"result","id":"b","group":"g","name":"AV1 on AMD (AMF)","status":"skipped","seconds":0,"detail":"no AMD card"})j");
        sc.feedLine(R"j({"event":"result","id":"c","group":"g","name":"Çıktı","status":"fail","seconds":1.5,"detail":"lasts 1.00 s"})j");
        sc.feedLine("x265 [info]: not JSON at all");  // stray output is ignored
        QCOMPARE(sc.done(), 3);
        QCOMPARE(sc.passed(), 1);
        QCOMPARE(sc.skipped(), 1);
        QCOMPARE(sc.failed(), 1);
        QVERIFY(sc.current().isEmpty());
        QCOMPARE(sc.results().at(2).toMap()["name"].toString(), QString("Çıktı"));
        sc.feedLine(R"j({"event":"done","passed":1,"failed":1,"skipped":1,"total":3,"seconds":12,"stopped":false,"zip":"C:/Users/T/Desktop/Reflekt self-test 0.3.3 2026-12-14 1540.zip"})j");
        sc.ended(1, false);  // exit code 1: something failed, and the zip is saved
        QCOMPARE(sc.state(), QString("done"));
        QCOMPARE(sc.zipName(), QString("Reflekt self-test 0.3.3 2026-12-14 1540.zip"));
        QVERIFY(sc.error().isEmpty());
        QCOMPARE(finished.count(), 1);
    }
    void selfCheckReportsAProgramThatEndsWithoutResults() {
        SelfCheck sc;
        sc.feedLine(R"j({"event":"plan","checks":[{"id":"a"}]})j");
        sc.ended(3, true);
        QCOMPARE(sc.state(), QString("error"));
        QVERIFY(!sc.error().isEmpty());
        // The program missing altogether: an error, not a page stuck on "Running".
        SelfCheck missing;
        missing.setProgram(QDir::temp().filePath("no-such-reflekt-cli.exe"));
        QSignalSpy finished(&missing, &SelfCheck::finished);
        missing.run();
        // QProcess can report a program that won't start inside run() itself, so the
        // signal may already be in the spy before there's anything to wait for.
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0, 10000);
        QCOMPARE(missing.state(), QString("error"));
        QVERIFY(!missing.running());
    }

    void readOnlySceneRejectsMutationsAndExportChecksWrite() {
        QJsonObject future = loadLibrary("youtube-1080p60-nvenc-hevc.json");
        future["schemaVersion"] = 99;
        SceneDoc ro(future);
        QVERIFY(ro.readOnly());
        QVERIFY(ro.addNode("filter", {{"filter", "scale"}, {"media", "video"}}, 0, 0).isEmpty());
        QVERIFY(!ro.connectNodes("vin", "venc"));
        QVERIFY(!ro.save());
        QVERIFY(!ro.exportTo(QDir(store_.path()).filePath("no-such-dir/scene.json")));
        const QString okPath = QDir(store_.path()).filePath("exported-scene.json");
        QVERIFY(ro.exportTo(okPath));
        QFile f(okPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(f.readAll()).object()["schemaVersion"].toInt(), 99);
    }

    void studioRejectsTraversalAndGarbageImportAndDecodesUrls() {
        QVERIFY(Core::instance().readScene("../escape").isEmpty());
        QVERIFY(Core::instance().readScene("").isEmpty());
        Studio st(nullptr);
        QVERIFY(!st.deleteScene("../escape"));
        QVERIFY(st.revisions("../scenes").isEmpty());
        QVERIFY(!Core::isSceneId("C:other"));
        QVERIFY(!Core::isSceneId("00000000-0000-4000-8000-0000000000d9\\file"));
        const auto preview = st.previewQuick({{"platform", "youtube"}, {"preferHardware", false}, {"targetSizeMB", 10}});
        QVERIFY(preview["cappedQuality"].toBool());
        QCOMPARE(st.urlToLocalPath(QUrl::fromLocalFile(QString::fromUtf8("C:/Yeni Klas\u00f6r/a #1.mp4"))),
                 QString::fromUtf8("C:/Yeni Klas\u00f6r/a #1.mp4"));
        // Arbitrary JSON without nodes[] must be rejected by importScene.
        const QString junk = QDir(store_.path()).filePath("junk.json");
        QFile f(junk);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"hello":"world"})");
        f.close();
        QVERIFY(st.importScene(QUrl::fromLocalFile(junk)).isEmpty());
        // Non-numeric history files must not appear as rev 0.
        const QString sid = "00000000-0000-4000-8000-0000000000d9";
        QJsonObject s = loadLibrary("discord-small-nvenc-h264.json");
        s["id"] = sid;
        s["revision"] = 0;
        QString err;
        QVERIFY2(Core::instance().saveScene(s, 0, nullptr, &err), qPrintable(err));
        QDir().mkpath(Core::instance().storeDir() + "/history/" + sid);
        QFile stray(Core::instance().storeDir() + "/history/" + sid + "/notes.json");
        QVERIFY(stray.open(QIODevice::WriteOnly));
        stray.write("{}");
        stray.close();
        const QVariantList revs = st.revisions(sid);
        for (const auto& rv : revs) QVERIFY(rv.toMap()["revision"].toInt() > 0);
    }

    void updateUrlAndSha256Hardening() {
        QVERIFY(!allowedUrl(QUrl("https:///nohost/latest.json")));
        const QByteArray badSha = QJsonDocument(QJsonObject{{"version", "1.0"}, {"url", "https://updates.example.com/a.exe"},
                                                            {"sha256", "not-hex!" + QString(64, '0')}}).toJson();
        QVERIFY(!parseManifest(badSha).valid);
        const QByteArray malformed = QJsonDocument(QJsonObject{{"version", "1.0"}, {"url", "https://updates.example.com/a.exe"},
                                                                {"sha256", QString(63, 'a') + "!"}}).toJson();
        QVERIFY(!parseManifest(malformed).valid);
        const QByteArray paddedSha = QJsonDocument(QJsonObject{{"version", "1.0"}, {"url", "https://updates.example.com/a.exe"},
                                                              {"sha256", QString(64, 'a') + " "}}).toJson();
        QVERIFY(parseManifest(paddedSha).valid);  // surrounding whitespace trimmed
    }

    void estimateHandlesSideSurroundAndZeroHeight() {
        QJsonObject s;
        s["nodes"] = QJsonArray{
            QJsonObject{{"id", "aenc"}, {"type", "encoder"}, {"data", QJsonObject{{"media", "audio"}, {"encoder", "pcm_s24le"},
                        {"channelLayout", "5.1(side)"}, {"sampleRate", 48000}}}}};
        s["links"] = QJsonArray{};
        const SizeEstimate e51 = estimateSize(s);
        QVERIFY(e51.valid);
        QCOMPARE(e51.audioKbps, 48000.0 * 6 * 24 / 1000.0);

        s["nodes"] = QJsonArray{
            QJsonObject{{"id", "aenc"}, {"type", "encoder"}, {"data", QJsonObject{{"media", "audio"}, {"encoder", "pcm_s24le"},
                        {"channelLayout", "7.1"}, {"sampleRate", 48000}}}}};
        QCOMPARE(estimateSize(s).audioKbps, 48000.0 * 8 * 24 / 1000.0);
        const auto scaled = QJsonDocument::fromJson(R"({
            "nodes":[{"id":"scale","type":"filter","data":{"filter":"scale","options":{"h":"720"}}},
                     {"id":"enc","type":"encoder","data":{"media":"video","encoder":"libx264"}}],
            "links":[{"from":{"node":"scale"},"to":{"node":"enc"}}]
        })").object();
        QVERIFY(!estimateSize(scaled, 1920, 0, 60).valid);
    }

    void localCommandAcceptsSplitMessagesAndRejectsOversize() {
        QLocalServer server;
        QVERIFY(server.listen(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        QList<QByteArray> commands;
        for (const QByteArray tail : {QByteArray("clip"), QByteArray("longer")}) {
            QLocalSocket client;
            client.connectToServer(server.serverName());
            QVERIFY(client.waitForConnected(2000));
            QTRY_VERIFY(server.hasPendingConnections());
            QPointer<QLocalSocket> peer = server.nextPendingConnection();
            readLocalCommand(peer, 9, [&](const QByteArray& data) { commands << data; });
            QSignalSpy received(peer, &QLocalSocket::readyRead);
            QCOMPARE(client.write("open "), 5);
            client.flush();
            QTRY_VERIFY(!received.isEmpty());
            QCOMPARE(peer->bytesAvailable(), 0);
            QCOMPARE(commands.size(), tail == "clip" ? 0 : 1);
            QCOMPARE(client.write(tail), tail.size());
            client.disconnectFromServer();
            QTRY_VERIFY(peer.isNull());
        }
        QCOMPARE(commands, QList<QByteArray>{"open clip"});
    }
};

QTEST_GUILESS_MAIN(StudioTests)
#include "studio_tests.moc"
