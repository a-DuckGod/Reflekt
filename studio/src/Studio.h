// Application controller exposed to QML as `studio`.
#pragma once

#include "SceneDoc.h"
#include "SceneTest.h"
#include "SelfCheck.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantList>

class QQmlEngine;

namespace studio {

class Studio : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool coreOk READ coreOk CONSTANT)
    Q_PROPERTY(QString coreError READ coreError CONSTANT)
    Q_PROPERTY(QVariantList scenes READ scenes NOTIFY scenesChanged)
    Q_PROPERTY(QVariantList library READ library NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList docs READ docs NOTIFY docsChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentChanged)
    Q_PROPERTY(studio::SceneDoc* current READ current NOTIFY currentChanged)
    Q_PROPERTY(QString page READ page WRITE setPage NOTIFY pageChanged)  // quick graph test library diff settings selftest
    Q_PROPERTY(studio::SceneTest* sceneTest READ sceneTest CONSTANT)
    Q_PROPERTY(studio::SelfCheck* selfCheck READ selfCheck CONSTANT)  // the tester self-test (Self-test page)
    Q_PROPERTY(QVariantList encoders READ encoders CONSTANT)
    Q_PROPERTY(QVariantList filters READ filters CONSTANT)
    Q_PROPERTY(QVariantList muxers READ muxers CONSTANT)
    Q_PROPERTY(QVariantMap ffmpeg READ ffmpeg CONSTANT)
    Q_PROPERTY(QVariantMap system READ system CONSTANT)
    Q_PROPERTY(QStringList hardwareSummary READ hardwareSummary CONSTANT)
    Q_PROPERTY(QString storeDir READ storeDir CONSTANT)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY settingsChanged)       // system light dark
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY settingsChanged)  // en tr
    Q_PROPERTY(int logLevel READ logLevel WRITE setLogLevel NOTIFY settingsChanged)
    Q_PROPERTY(bool logToFile READ logToFile WRITE setLogToFile NOTIFY settingsChanged)
    Q_PROPERTY(int logRetentionDays READ logRetentionDays WRITE setLogRetentionDays NOTIFY settingsChanged)
    Q_PROPERTY(QString ffmpegDir READ ffmpegDir WRITE setFfmpegDir NOTIFY settingsChanged)
    Q_PROPERTY(bool micaActive READ micaActive WRITE setMicaActive NOTIFY settingsChanged)
    Q_PROPERTY(QString toast READ toast NOTIFY toastChanged)
    Q_PROPERTY(QVariantMap platformNames READ platformNames NOTIFY languageApplied)  // Quick platform id -> name
    Q_PROPERTY(bool welcomeSeen READ welcomeSeen WRITE setWelcomeSeen NOTIFY settingsChanged)  // the first-run introduction
    Q_PROPERTY(bool advancedUi READ advancedUi WRITE setAdvancedUi NOTIFY settingsChanged)     // "Show advanced details"
    Q_PROPERTY(bool selfTest READ selfTest CONSTANT)  // --self-test / --measure: no introduction, no network

public:
    explicit Studio(QQmlEngine* engine, QObject* parent = nullptr);

    bool coreOk() const;
    QString coreError() const;
    QVariantList scenes() const { return scenes_; }
    QVariantList library() const;
    QVariantList docs() const;
    int currentIndex() const { return current_; }
    void setCurrentIndex(int i);
    SceneDoc* current() const { return current_ >= 0 && current_ < docs_.size() ? docs_[current_] : nullptr; }
    QString page() const { return page_; }
    void setPage(const QString& p);
    SceneTest* sceneTest() { return &test_; }
    SelfCheck* selfCheck() { return &selfCheck_; }
    QVariantList encoders() const { return encoders_; }
    QVariantList filters() const { return filters_; }
    QVariantList muxers() const { return muxers_; }
    QVariantMap ffmpeg() const;
    QVariantMap system() const;
    QStringList hardwareSummary() const;
    QString storeDir() const;
    QString theme() const;
    void setTheme(const QString& t);
    QString language() const;
    void setLanguage(const QString& l);
    int logLevel() const;
    void setLogLevel(int l);
    bool logToFile() const;
    void setLogToFile(bool b);
    int logRetentionDays() const;
    void setLogRetentionDays(int d);
    QString ffmpegDir() const;
    void setFfmpegDir(const QString& d);
    bool micaActive() const { return mica_; }
    void setMicaActive(bool m);
    QString toast() const { return toast_; }
    QVariantMap platformNames() const;
    bool welcomeSeen() const;
    void setWelcomeSeen(bool seen);
    bool advancedUi() const;
    void setAdvancedUi(bool on);
    bool selfTest() const { return selfTest_; }
    void setSelfTest(bool on) { selfTest_ = on; }  // before the QML loads
    QSet<QString> usableEncoders() const;
    // After a new translator is installed: refresh texts built in C++ (node titles, platform names).
    void applyLanguage();

    // ---- scenes ----
    Q_INVOKABLE void openScene(const QString& id);
    Q_INVOKABLE void closeDoc(int index);
    // Bring an open scene to the front, on its own page (from Home or a tool page too).
    Q_INVOKABLE void showDoc(int index);
    Q_INVOKABLE QString newScene(const QString& templ);  // quick | simple | filters | blank
    // A saved, opened Quick scene with these settings (QuickSettings keys; missing ones default).
    // What Quick settings would make, without saving: {mbPerMinute, low, high, notes, video, container}.
    Q_INVOKABLE QVariantMap previewQuick(const QVariantMap& settings) const;
    Q_INVOKABLE QString newQuickScene(const QVariantMap& settings, const QString& name = {}, const QString& description = {});
    Q_INVOKABLE QString duplicateScene(const QString& id);
    Q_INVOKABLE bool renameScene(const QString& id, const QString& name);
    Q_INVOKABLE bool deleteScene(const QString& id);  // to the Recycle Bin
    Q_INVOKABLE QString importScene(const QUrl& file);
    // The store's form of an imported file's id (a lowercase UUID; "ABC…" → "abc…"), or
    // empty when it isn't a UUID at all and the import needs a new one.
    static QString storeIdFor(const QString& fileId);
    Q_INVOKABLE bool exportScene(const QString& id, const QUrl& file);
    Q_INVOKABLE QString useLibraryScene(const QString& id);
    Q_INVOKABLE QVariantList revisions(const QString& id) const;  // [{revision, label, path}]
    Q_INVOKABLE QVariantList diff(const QString& aId, int aRev, const QString& bId, int bRev) const;
    Q_INVOKABLE void refresh();

    // ---- capabilities ----
    Q_INVOKABLE QVariantMap encoderInfo(const QString& name) const;
    Q_INVOKABLE QVariantList encoderOptions(const QString& name) const;
    Q_INVOKABLE QVariantList filterOptions(const QString& name) const;
    Q_INVOKABLE QVariantList muxerOptions(const QString& name) const;

    // ---- misc ----
    Q_INVOKABLE void copyText(const QString& text);
    Q_INVOKABLE void openLogFolder();
    Q_INVOKABLE void openFolder(const QString& path);
    Q_INVOKABLE void revealFile(const QString& path) const;
    Q_INVOKABLE QString urlToLocalPath(const QUrl& url) const;
    Q_INVOKABLE void showToast(const QString& text);
    Q_INVOKABLE QString quickPlatformName(const QString& id) const;
    Q_INVOKABLE QStringList quickPlatforms() const;

    void restoreTabs();
    void saveTabs() const;

signals:
    void scenesChanged();
    void libraryChanged();
    void docsChanged();
    void currentChanged();
    void pageChanged();
    void settingsChanged();
    void toastChanged();
    void languageChangeRequested(const QString& lang);
    void languageApplied();

private:
    void rescan();
    void loadLibrary();
    QVariantList lookupOptions(const QString& section, QHash<QString, QJsonArray>& rawCache,
                               QHash<QString, QVariantList>& varCache, const QString& name) const;
    int docIndex(const QString& id) const;
    QJsonObject findLibraryScene(const QString& id) const;

    QQmlEngine* engine_;
    QVariantList scenes_, library_, encoders_, filters_, muxers_;
    QHash<QString, QVariantMap> encoderInfoMap_;
    mutable bool rawIndexed_ = false;
    mutable QHash<QString, QJsonArray> rawEncOpts_, rawFltOpts_, rawMuxOpts_;
    mutable QHash<QString, QVariantList> encoderOpts_, filterOpts_, muxerOpts_;
    QVariantMap ffmpeg_, system_;
    QStringList hardwareSummary_;
    mutable bool libraryLoaded_ = false;
    QList<SceneDoc*> docs_;
    int current_ = -1;
    QString page_ = "quick";
    SceneTest test_;
    SelfCheck selfCheck_;
    QFileSystemWatcher watcher_;
    QTimer rescanTimer_, toastTimer_;
    bool mica_ = false;
    bool selfTest_ = false;
    QString toast_;
};

}  // namespace studio
