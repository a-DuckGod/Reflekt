// Unit tests for Reflekt Transcode's pure logic: media detection, output naming,
// watch-folder stability.
#include "Core.h"
#include "JobModel.h"
#include "Naming.h"
#include "WatchFolders.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace transcode;

class TranscodeTests : public QObject {
    Q_OBJECT
    const QDateTime now = QDateTime(QDate(2026, 10, 18), QTime(14, 5, 9));
    static bool none(const QString&) { return false; }

private slots:
    void mediaFiles() {
        QVERIFY(isMediaFile("C:/a/clip.MOV"));
        QVERIFY(isMediaFile("x.mkv"));
        QVERIFY(isMediaFile("song.flac"));
        QVERIFY(!isMediaFile("notes.txt"));
        QVERIFY(!isMediaFile("download.mp4.part"));
        QVERIFY(!isMediaFile("noext"));
    }

    void skipUnpublishedExports() {
        QVERIFY(!isMediaFile("C:/inbox/.reflekt-098abcde-67606566.partial/movie.mp4"));
        QVERIFY(!isMediaFile(".reflekt-00000000-FFFFFFFF.partial/clip.mkv"));
        QVERIFY(isMediaFile("C:/inbox/.reflekt-home.partial/movie.mp4"));
        QVERIFY(isMediaFile("C:/inbox/published/movie.mp4"));
    }

    void nextToSource() {
        OutputRule r;
        QCOMPARE(outputPathFor("C:/v/clip.mov", "S", "mp4", r, now, none), QString("C:/v/clip.mp4"));
    }

    void neverOverwritesTheSource() {
        OutputRule r;
        QCOMPARE(outputPathFor("C:/v/clip.mp4", "S", "mp4", r, now, none), QString("C:/v/clip (Reflekt).mp4"));
        QCOMPARE(outputPathFor("C:/v/CLIP.mp4", "S", "MP4", r, now, none).toLower(), QString("c:/v/clip (reflekt).mp4"));
    }

    void numbersWhenTaken() {
        OutputRule r;
        QSet<QString> taken{"C:/v/clip.mp4", "C:/v/clip (2).mp4"};
        auto exists = [&](const QString& p) { return taken.contains(p); };
        QCOMPARE(outputPathFor("C:/v/clip.mov", "S", "mp4", r, now, exists), QString("C:/v/clip (3).mp4"));
    }

    void numbersKeepPercentSignsInTheName() {
        OutputRule r;
        QSet<QString> taken{"C:/v/50%2 off %1.mp4"};
        auto exists = [&](const QString& p) { return taken.contains(p); };
        QCOMPARE(outputPathFor("C:/v/50%2 off %1.mov", "S", "mp4", r, now, exists), QString("C:/v/50%2 off %1 (2).mp4"));
    }

    void folderAndTokens() {
        OutputRule r{"folder", "D:/out", "{name} - {scene} {date} {time}"};
        QCOMPARE(outputPathFor("C:/v/clip.mov", "YouTube 1080p", "mp4", r, now, none),
                 QString("D:/out/clip - YouTube 1080p 2026-10-18 14-05-09.mp4"));
    }

    void unsafeCharactersReplaced() {
        OutputRule r{"source", "", "{name} {scene}"};
        QCOMPARE(outputPathFor("C:/v/clip.mov", "a/b:c*?", "mkv", r, now, none), QString("C:/v/clip a_b_c__.mkv"));
    }

    void emptyPatternFallsBack() {
        OutputRule r{"source", "", "   "};
        QCOMPARE(outputPathFor("C:/v/clip.mov", "S", "mkv", r, now, none), QString("C:/v/clip.mkv"));
    }

    void trailingDotsAndRelativeSourceCollision() {
        OutputRule trailing{"source", "", "{name}..."};
        QCOMPARE(outputPathFor("C:/v/clip.mov", "S", "mp4", trailing, now, none), QString("C:/v/clip.mp4"));
        OutputRule dotOnly{"source", "", ".."};
        QCOMPARE(outputPathFor("C:/v/clip.mov", "S", "mp4", dotOnly, now, none), QString("C:/v/clip.mp4"));
        OutputRule rel{"folder", ".", "{name}"};
        const QString src = QDir(".").absoluteFilePath("clip.mp4");
        QCOMPARE(QFileInfo(outputPathFor(src, "S", "mp4", rel, now, none)).fileName(), QString("clip (Reflekt).mp4"));
    }

    void jobModelCountsAndEtaClamp() {
        JobModel m;
        Job a; a.source = "a.mp4"; a.state = Job::Probing;
        Job b; b.source = "b.mp4"; b.state = Job::Cancelled;
        Job c; c.source = "c.mp4"; c.state = Job::Running; c.progress = 1.25; c.started = QDateTime::currentDateTime().addSecs(-10);
        m.add(a);
        m.add(b);
        const int cid = m.add(c);
        QCOMPARE(m.probing(), 1);
        QCOMPARE(m.cancelled(), 1);
        QCOMPARE(m.running(), 1);
        QCOMPARE(m.data(m.index(2), JobModel::EtaRole).toInt(), 0);
        m.removeFinished();
        QCOMPARE(m.cancelled(), 0);
        QVERIFY(m.find(cid) != nullptr);
    }

    void stability() {
        StabilityTracker t(3000);
        QDateTime m1 = now, m2 = now.addSecs(1);
        QVERIFY(!t.observe("f", 100, m1, 0, true));        // first sight
        QVERIFY(!t.observe("f", 200, m2, 1000, true));     // still growing
        QVERIFY(!t.observe("f", 200, m2, 2000, true));     // quiet for 1 s
        QVERIFY(!t.observe("f", 200, m2, 4500, false));    // quiet long enough, but still open for writing
        QVERIFY(t.observe("f", 200, m2, 5000, true));      // settled
        QVERIFY(!t.observe("f", 200, m2, 9000, true));     // reported once only
        QVERIFY(!t.observe("g", 0, m1, 0, true));
        QVERIFY(!t.observe("g", 0, m1, 9000, true));       // empty files never count
    }

    // The open check (a CreateFile on the real folder) runs only once the file has been quiet
    // long enough, not on every scan while it grows.
    void stabilityOpensOnlyWhenQuiet() {
        StabilityTracker t(3000);
        int opened = 0;
        bool writable = false;
        auto probe = [&] { ++opened; return writable; };
        QDateTime m1 = now, m2 = now.addSecs(1);
        QVERIFY(!t.observe("f", 100, m1, 0, probe));
        QVERIFY(!t.observe("f", 200, m2, 1000, probe));
        QVERIFY(!t.observe("f", 200, m2, 2000, probe));
        QCOMPARE(opened, 0);                               // still settling: never opened
        QVERIFY(!t.observe("f", 200, m2, 4500, probe));    // quiet, but still open elsewhere
        QCOMPARE(opened, 1);
        writable = true;
        QVERIFY(t.observe("f", 200, m2, 5000, probe));
        QCOMPARE(opened, 2);
        QVERIFY(!t.observe("f", 200, m2, 9000, probe));    // reported once, and not opened again
        QCOMPARE(opened, 2);
        t.forget("f");
        QVERIFY(!t.observe("f", 200, m2, 9500, probe));    // forgotten: a first sight again
        QCOMPARE(opened, 2);
    }

    // Real folder, real timers: a file still being written isn't reported; once
    // closed and quiet it is, exactly once; Reflekt's outputs and non-media are ignored.
    void watchFolderEndToEnd() {
        QTemporaryDir store, folder;
        qputenv("REFLEKT_STORE_DIR", store.path().toUtf8());
        QCoreApplication::setOrganizationName("Reflekt");
        QCoreApplication::setApplicationName("Reflekt Transcode Tests");
        QSettings().remove("watchFolders");
        WatchFolders w(nullptr, 100, 20);
        QSignalSpy ready(&w, &WatchFolders::fileReady);
        w.add(folder.path());

        QFile growing(folder.filePath("recording.mp4"));
        QVERIFY(growing.open(QIODevice::WriteOnly));
        growing.write(QByteArray(4096, 'x'));
        growing.flush();
        QFile notes(folder.filePath("notes.txt"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("not media");
        notes.close();
        QFile out(folder.filePath("ours.mkv"));
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(QByteArray(4096, 'y'));
        out.close();
        w.ignorePath(out.fileName());

        QTest::qWait(300);  // well past the injected quiet time, but still open for writing
        QCOMPARE(ready.count(), 0);
        growing.close();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 2000);
        QCOMPARE(QFileInfo(ready.first().at(0).toString()).fileName(), QString("recording.mp4"));
        w.markHandled(growing.fileName());
        QTest::qWait(250);
        QCOMPARE(ready.count(), 1);  // never twice
    }

    void watchFolderForgetsDeletedAndChangedFiles() {
        QTemporaryDir store, folder;
        qputenv("REFLEKT_STORE_DIR", store.path().toUtf8());
        QCoreApplication::setOrganizationName("Reflekt");
        QCoreApplication::setApplicationName("Reflekt Transcode Tests");
        QSettings().remove("watchFolders");
        auto make = [&](const QString& name, int bytes) {
            QFile f(folder.filePath(name));
            if (f.open(QIODevice::WriteOnly)) f.write(QByteArray(bytes, 'x'));
            return f.fileName();
        };
        auto keyOf = [](const QString& p, qint64 size, qint64 mtime) {
            return QString("%1|%2|%3").arg(QDir::cleanPath(QFileInfo(p).absoluteFilePath()).toLower()).arg(size).arg(mtime);
        };
        const QString kept = make("kept.mp4", 100);
        const QString changed = make("changed.mp4", 100);
        const QString keptKey = keyOf(kept, 100, QFileInfo(kept).lastModified().toMSecsSinceEpoch());
        const QString changedKey = keyOf(changed, 50, QFileInfo(changed).lastModified().toMSecsSinceEpoch());  // stale size
        const QString deletedKey = keyOf(folder.filePath("deleted.mp4"), 10, 1);
        const QString offlineKey = keyOf(folder.filePath("offline-share/clip.mp4"), 10, 1);  // folder unreachable
        const QString malformedKey = QStringLiteral("onlyonebar|123");
        // The core context (and its store folder) is created once per process, by whichever
        // test gets there first.
        const QString storeDir = studio::Core::instance().storeDir();
        QVERIFY(!storeDir.isEmpty());
        QDir().mkpath(storeDir);
        QFile list(QDir(storeDir).filePath("transcode-watch.json"));
        QVERIFY(list.open(QIODevice::WriteOnly));
        list.write(QJsonDocument(QJsonArray{keptKey, changedKey, deletedKey, offlineKey, malformedKey}).toJson());
        list.close();

        WatchFolders w(nullptr, 100, 20);
        QVERIFY(list.open(QIODevice::ReadOnly));
        QSet<QString> saved;
        for (const auto& v : QJsonDocument::fromJson(list.readAll()).array()) saved.insert(v.toString());
        QCOMPARE(saved, (QSet<QString>{keptKey, offlineKey}));
    }

    void watchFolderEmptyOutputFolderDoesNotIgnoreCwd() {
        QTemporaryDir store, folder;
        qputenv("REFLEKT_STORE_DIR", store.path().toUtf8());
        QCoreApplication::setOrganizationName("Reflekt");
        QCoreApplication::setApplicationName("Reflekt Transcode Tests");
        QSettings().remove("watchFolders");
        WatchFolders w(nullptr, 50, 20);
        QSignalSpy ready(&w, &WatchFolders::fileReady);
        const QString id = w.add(folder.path());
        w.setField(id, "outputFolder", "");
        w.setField(id, "outputMode", "folder");
        const QString oldCwd = QDir::currentPath();
        struct RestoreCwd {
            QString dir;
            ~RestoreCwd() { QDir::setCurrent(dir); }
        } restore{oldCwd};
        QVERIFY(QDir::setCurrent(folder.path()));
        QFile clip(folder.filePath("clip.mp4"));
        QVERIFY(clip.open(QIODevice::WriteOnly));
        clip.write(QByteArray(1024, 'z'));
        clip.close();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 2000);
    }
};

QTEST_GUILESS_MAIN(TranscodeTests)  // event loop for the watch-folder timers
#include "transcode_tests.moc"
