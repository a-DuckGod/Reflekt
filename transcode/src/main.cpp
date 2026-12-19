// Reflekt Transcode entry point.
//   ReflektTranscode.exe [files or folders...] [--scene <id>] [--start] [--self-test <dir>]
// A second launch hands its files to the running window (e.g. Explorer "Send to").
#include "App.h"
#include "CrashHandler.h"
#include "InputMode.h"
#include "Mica.h"
#include "Updater.h"

#include <reflekt/product_config.h>

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include "LocalCommand.h"
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QStyleHints>
#include <QElapsedTimer>
#include <QFont>
#include <QFontDatabase>
#include <QTimer>
#include <QTranslator>
#include <QtQml/qqmlextensionplugin.h>

#include <memory>

Q_IMPORT_QML_PLUGIN(Reflekt_UiPlugin)
Q_IMPORT_QML_PLUGIN(ReflektStylePlugin)

using namespace transcode;

namespace {

int g_qmlProblems = 0;
QtMessageHandler g_prevHandler = nullptr;

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (type != QtDebugMsg && type != QtInfoMsg) ++g_qmlProblems;
    if (g_prevHandler) g_prevHandler(type, ctx, msg);
    fprintf(stderr, "%s\n", qPrintable(msg));
}

bool loadLanguage(QTranslator& tr, const QString& lang) {
    QCoreApplication::removeTranslator(&tr);
    if (lang == "en") return true;
    if (!tr.load(":/i18n/reflekt_transcode_" + lang + ".qm")) return false;
    return QCoreApplication::installTranslator(&tr);
}

QString serverName() { return "ReflektTranscode-" + qEnvironmentVariable("USERNAME"); }

}  // namespace

int main(int argc, char* argv[]) {
    studio::installCrashHandler();
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(REFLEKT_VENDOR);
    QCoreApplication::setApplicationName(REFLEKT_TRANSCODER_NAME);
    QCoreApplication::setApplicationVersion(REFLEKT_VERSION);
    QQuickStyle::setStyle("ReflektStyle");  // ui/style: rounded menus, tooltips, spin boxes, scroll bars, as in Studio
    QQuickWindow::setTextRenderType(QQuickWindow::QtTextRendering);  // smooth text, as in Studio (its main.cpp says why)
    if (QFontDatabase::hasFamily("Segoe UI Variable")) {  // plain Text items: the controls' family (Theme.fontFamily)
        QFont f = QGuiApplication::font();
        f.setFamily("Segoe UI Variable");
        QGuiApplication::setFont(f);
    }

    QCommandLineParser cli;
    cli.addHelpOption();
    cli.addPositionalArgument("files", "Media files or folders to queue.", "[files...]");
    QCommandLineOption sceneOpt("scene", "Scene id for the files given here.", "id");
    QCommandLineOption startOpt("start", "Start the queue right away.");
    QCommandLineOption selfTestOpt("self-test", "Queue the given files, render the pages to PNG files in <dir> and exit.", "dir");
    cli.addOptions({sceneOpt, startOpt, selfTestOpt});
    cli.process(app);
    const bool selfTest = cli.isSet(selfTestOpt);
    if (selfTest) QCoreApplication::setApplicationName(QString(REFLEKT_TRANSCODER_NAME) + " SelfTest");

    QStringList files;
    for (const QString& f : cli.positionalArguments()) files << QFileInfo(f).absoluteFilePath();

    if (!selfTest) {
        QLocalSocket probe;
        probe.connectToServer(serverName());
        if (probe.waitForConnected(300)) {
            QJsonObject msg{{"files", QJsonArray::fromStringList(files)}, {"scene", cli.value(sceneOpt)}, {"start", cli.isSet(startOpt)}};
            studio::allowOtherProcessToComeForward();  // we were started from the front app: pass that on
            probe.write(QJsonDocument(msg).toJson(QJsonDocument::Compact));
            probe.flush();
            probe.disconnectFromServer();
            if (probe.state() != QLocalSocket::UnconnectedState) probe.waitForDisconnected(1000);
            return 0;
        }
    }

    g_prevHandler = qInstallMessageHandler(messageHandler);
    QTranslator translator;
    loadLanguage(translator, QSettings().value("language", "en").toString());

    auto enginePtr = std::make_unique<QQmlApplicationEngine>();
    QQmlApplicationEngine& engine = *enginePtr;
    App appCtl;
    qmlRegisterUncreatableType<JobModel>("Reflekt.Transcode.Backend", 1, 0, "JobModel", "from app");
    qmlRegisterUncreatableType<WatchFolders>("Reflekt.Transcode.Backend", 1, 0, "WatchFolders", "from app");
    studio::Updater updater("transcode");
    if (selfTest) updater.stopAutomaticChecks();  // screenshots: no network
    engine.rootContext()->setContextProperty("updater", &updater);
    // Update now: close, so the installer can replace our files (finish() starts it; it reopens us).
    QObject::connect(&updater, &studio::Updater::quitRequested, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    studio::InputMode inputMode;
    engine.rootContext()->setContextProperty("inputMode", &inputMode);
    engine.rootContext()->setContextProperty("app", &appCtl);
    QObject::connect(&appCtl, &App::languageChangeRequested, &engine, [&](const QString& lang) {
        loadLanguage(translator, lang);
        engine.retranslate();
    });

    engine.loadFromModule("Reflekt.Transcode", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (window && QGuiApplication::platformName() == "windows") {
        // Our own title bar: give the frameless window back the snap, minimise and rounded
        // corners of a framed one (Qt drops the styles again on some state changes).
        studio::prepareFramelessWindow(window);
        QObject::connect(window, &QWindow::visibilityChanged, window, [window] { studio::prepareFramelessWindow(window); });
    }

    auto applyBackdrop = [&] {
        QString theme = appCtl.theme();
        bool dark = theme == "dark" || (theme == "system" && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        bool mica = !selfTest && studio::enableMica(window, dark);
        if (!mica) studio::setDarkTitleBar(window, dark);
        appCtl.setMicaActive(mica);
    };
    applyBackdrop();
    QString lastTheme = appCtl.theme();  // not a function-static: that would capture the theme after it changed
    QObject::connect(&appCtl, &App::settingsChanged, window, [&] {
        if (appCtl.theme() != lastTheme) { lastTheme = appCtl.theme(); applyBackdrop(); }
    });
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, window, applyBackdrop);

    QLocalServer server;
    if (!selfTest) {
        QLocalServer::removeServer(serverName());
        server.listen(serverName());
        QObject::connect(&server, &QLocalServer::newConnection, &app, [&] {
            while (QLocalSocket* s = server.nextPendingConnection()) {
                studio::readLocalCommand(s, 1 << 20, [&](const QByteArray& bytes) {
                    QJsonObject msg = QJsonDocument::fromJson(bytes).object();
                    QStringList f;
                    for (const auto& v : msg["files"].toArray()) f << v.toString();
                    if (!f.isEmpty()) appCtl.addPaths(f, msg["scene"].toString());
                    if (msg["start"].toBool()) appCtl.setRunning(true);
                    if (window) studio::bringToFront(window);
                });
            }
        });
    }

    if (!files.isEmpty()) appCtl.addPaths(files, cli.value(sceneOpt));
    if (cli.isSet(startOpt)) appCtl.setRunning(true);

    if (selfTest) {
        // Queue -> run to the end -> shots of each page; exit code = number of Qt/QML warnings.
        const QString dir = cli.value(selfTestOpt);
        QDir().mkpath(dir);
        window->resize(1400, 860);
        struct Shot { QString page, theme, file, lang; };
        QList<Shot> shots = {{"queue", "light", "01-queue-pending-light"}, {"queue", "light", "02-queue-running-light"},
                             {"queue", "light", "03-queue-done-light"},    {"watch", "light", "04-watch-light"},
                             {"settings", "light", "05-settings-light"},   {"queue", "dark", "06-queue-done-dark"},
                             {"watch", "dark", "07-watch-dark"},           {"queue", "light", "08-queue-tr", "tr"},
                             {"queue", "light", "09-update-ready-light"}};  // last: the update button stays up
        auto index = std::make_shared<int>(0);
        auto* timer = new QTimer(&app);
        timer->setInterval(900);
        QObject::connect(timer, &QTimer::timeout, &app, [&, index, timer, dir, shots] {
            const int i = *index;
            static QElapsedTimer waited;
            if (!waited.isValid()) waited.start();
            // Shot 2 wants a job under way; shot 3 waits for the queue to end (never longer than 3 minutes).
            const auto* jm = appCtl.jobs();
            const bool timeUp = waited.elapsed() > 180000;
            if (!timeUp && i == 2 && jm->running() == 0 && jm->done() + jm->failed() == 0) return;
            if (!timeUp && i == 3 && (jm->running() > 0 || jm->pending() > 0)) return;
            if (i > 0) window->grabWindow().save(dir + "/" + shots[i - 1].file + ".png");
            if (i == int(shots.size())) {
                timer->stop();
                fprintf(stderr, "self-test: %d QML/Qt warnings; %d done, %d failed\n", g_qmlProblems, appCtl.jobs()->done(),
                        appCtl.jobs()->failed());
                QCoreApplication::exit(g_qmlProblems + appCtl.jobs()->failed());
                return;
            }
            const Shot& s = shots[i];
            appCtl.setTheme(s.theme);
            appCtl.setLanguage(s.lang.isEmpty() ? "en" : s.lang);
            appCtl.setPage(s.page);
            if (i == 1) appCtl.setRunning(true);
            if (i == 3 && appCtl.watch()->entries().isEmpty()) appCtl.watch()->add(QDir::tempPath() + "/Reflekt watch demo");
            if (s.file.contains("update")) updater.setPreview("ready", "9.9.9");  // as when a new version waits
            ++*index;
        });
        timer->start();
    }

    const int rc = app.exec();
    enginePtr.reset();
    // An update the user asked for, or one that installs when Reflekt closes (Settings).
    if (!selfTest) updater.finish();
    return rc;
}
