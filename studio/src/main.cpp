// Reflekt Studio entry point.
//   ReflektStudio.exe [--scene <id>] [--page quick|graph|test|library|diff|settings] [--self-test <dir>]
#include "Mica.h"
#include "Studio.h"

#include <reflekt/product_config.h>

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>
#include <QTranslator>

#include <memory>

#include <windows.h>
#include <dbghelp.h>

using namespace studio;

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
    if (!tr.load(":/i18n/reflekt_studio_" + lang + ".qm")) return false;
    return QCoreApplication::installTranslator(&tr);
}

// Last-chance handler: print a symbolised stack to stderr (shows up in the
// self-test log and when launched from a console).
LONG WINAPI crashFilter(EXCEPTION_POINTERS* ep) {
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(proc, nullptr, TRUE);
    fprintf(stderr, "CRASH: exception 0x%08lX at %p\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = ctx.Rip; frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp; frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp; frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx, nullptr,
                                           SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i) {
        char buf[sizeof(SYMBOL_INFO) + 512]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{sizeof(line)};
        DWORD ldisp = 0;
        char mod[MAX_PATH] = "?";
        if (DWORD64 base = SymGetModuleBase64(proc, frame.AddrPC.Offset)) GetModuleFileNameA(HMODULE(base), mod, MAX_PATH);
        const bool hasSym = SymFromAddr(proc, frame.AddrPC.Offset, &disp, sym);
        const bool hasLine = SymGetLineFromAddr64(proc, frame.AddrPC.Offset, &ldisp, &line);
        const char* slash = strrchr(mod, '\\');
        fprintf(stderr, "  #%02d %s!%s %s:%lu\n", i, slash ? slash + 1 : mod,
                hasSym ? sym->Name : "?", hasLine ? line.FileName : "", hasLine ? line.LineNumber : 0);
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

QString serverName() { return "ReflektStudio-" + qEnvironmentVariable("USERNAME"); }

}  // namespace

int main(int argc, char* argv[]) {
    SetUnhandledExceptionFilter(crashFilter);
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(REFLEKT_VENDOR);
    QCoreApplication::setApplicationName(REFLEKT_EDITOR_NAME);
    QCoreApplication::setApplicationVersion(REFLEKT_VERSION);
    QQuickStyle::setStyle("Basic");

    QCommandLineParser cli;
    cli.addHelpOption();
    QCommandLineOption sceneOpt("scene", "Open this scene id.", "id");
    QCommandLineOption pageOpt("page", "Start on this page.", "page");
    QCommandLineOption selfTestOpt("self-test", "Render every page to PNG files in <dir> and exit.", "dir");
    cli.addOptions({sceneOpt, pageOpt, selfTestOpt});
    cli.process(app);
    const bool selfTest = cli.isSet(selfTestOpt);
    // The self-test flips theme/language; keep that out of the user's settings.
    if (selfTest) QCoreApplication::setApplicationName(QString(REFLEKT_EDITOR_NAME) + " SelfTest");

    // Single instance: a second launch (e.g. "Open in Reflekt Studio…" from Premiere)
    // hands its scene to the running window instead of opening another one.
    if (!selfTest) {
        QLocalSocket probe;
        probe.connectToServer(serverName());
        if (probe.waitForConnected(300)) {
            probe.write(("open " + cli.value(sceneOpt)).toUtf8());
            probe.waitForBytesWritten(1000);
            return 0;
        }
    }

    g_prevHandler = qInstallMessageHandler(messageHandler);

    QTranslator translator;
    loadLanguage(translator, QSettings().value("language", "en").toString());

    // Studio must outlive the QML scene: the engine (and its bindings on `studio`) goes first.
    auto enginePtr = std::make_unique<QQmlApplicationEngine>();
    QQmlApplicationEngine& engine = *enginePtr;
    Studio studio(&engine);
    qmlRegisterUncreatableType<SceneDoc>("Reflekt.Studio.Backend", 1, 0, "SceneDoc", "from studio");
    qmlRegisterUncreatableType<SceneTest>("Reflekt.Studio.Backend", 1, 0, "SceneTest", "from studio");
    engine.rootContext()->setContextProperty("studio", &studio);
    QObject::connect(&studio, &Studio::languageChangeRequested, &engine, [&](const QString& lang) {
        loadLanguage(translator, lang);
        engine.retranslate();
        studio.applyLanguage();
    });

    engine.loadFromModule("Reflekt.Studio", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());

    auto applyBackdrop = [&] {
        QString theme = studio.theme();
        bool dark = theme == "dark" || (theme == "system" && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        bool mica = !selfTest && QSettings().value("mica", true).toBool() && enableMica(window, dark);
        if (!mica) setDarkTitleBar(window, dark);
        studio.setMicaActive(mica);
    };
    applyBackdrop();
    QObject::connect(&studio, &Studio::settingsChanged, window, [&] {
        static QString last = studio.theme();
        if (studio.theme() != last) { last = studio.theme(); applyBackdrop(); }
    });
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, window, applyBackdrop);

    QLocalServer server;
    if (!selfTest) {
        QLocalServer::removeServer(serverName());
        server.listen(serverName());
        QObject::connect(&server, &QLocalServer::newConnection, &app, [&] {
            QLocalSocket* s = server.nextPendingConnection();
            QObject::connect(s, &QLocalSocket::readyRead, s, [&, s] {
                QString msg = QString::fromUtf8(s->readAll());
                if (msg.startsWith("open ")) {
                    QString id = msg.mid(5).trimmed();
                    if (!id.isEmpty()) studio.openScene(id);
                }
                window->showNormal();
                window->raise();
                window->requestActivate();
                s->deleteLater();
            });
        });
    }

    if (cli.isSet(sceneOpt)) studio.openScene(cli.value(sceneOpt));
    else studio.restoreTabs();
    if (cli.isSet(pageOpt)) studio.setPage(cli.value(pageOpt));

    if (selfTest) {
        // Render each page into PNGs for visual review; exit code = number of QML warnings.
        const QString dir = cli.value(selfTestOpt);
        QDir().mkpath(dir);
        window->resize(1600, 960);
        if (studio.docs().isEmpty() && !studio.scenes().isEmpty()) studio.openScene(studio.scenes().first().toMap()["id"].toString());
        struct Shot { QString page, theme, file, node, lang; };
        QList<Shot> shots = {{"quick", "light", "01-quick-light"}, {"graph", "light", "02-graph-light"},
                             {"graph", "light", "03-graph-encoder-light", "venc"}, {"graph", "light", "04-graph-muxer-light", "mux"},
                             {"test", "light", "05-scenetest-light"}, {"library", "light", "06-library-light"},
                             {"diff", "light", "07-diff-light"}, {"settings", "light", "08-settings-light"},
                             {"quick", "dark", "09-quick-dark"}, {"graph", "dark", "10-graph-encoder-dark", "venc"},
                             {"library", "dark", "11-library-dark"}, {"quick", "dark", "12-quick-dark-tr", "", "tr"},
                             {"graph", "light", "13-graph-encoder-light-tr", "venc", "tr"},
                             {"graph", "light", "14-postprocess-light", "+postprocess"},
                             {"graph", "dark", "15-network-dark", "+output.network"}};
        auto* index = new int(0);
        auto* timer = new QTimer(&app);
        timer->setInterval(900);
        QObject::connect(timer, &QTimer::timeout, &app, [&, index, timer, dir, shots] {
            if (studio.sceneTest()->running()) return;  // capture the Scene Test page once the run is done
            if (*index > 0) {
                const Shot& prev = shots[*index - 1];
                window->grabWindow().save(dir + "/" + prev.file + ".png");
            }
            if (*index == int(shots.size())) {
                timer->stop();
                fprintf(stderr, "self-test: %d QML/Qt warnings\n", g_qmlProblems);
                QCoreApplication::exit(g_qmlProblems);
                return;
            }
            const Shot& s = shots[*index];
            studio.setTheme(s.theme);
            if (studio.language() != (s.lang.isEmpty() ? "en" : s.lang)) studio.setLanguage(s.lang.isEmpty() ? "en" : s.lang);
            studio.setPage(s.page);
            QString node = s.node;
            if (node.startsWith('+') && studio.current()) {  // add a node of that type and select it
                const QString type = node.mid(1);
                QVariantMap data = type == "postprocess"
                    ? QVariantMap{{"command", "\"C:\\Tools\\notify.exe\" \"{output_path}\""}}
                    : QVariantMap{{"url", "srt://127.0.0.1:9000"}, {"protocolOptions", QVariantMap{{"latency", "200000"}}}};
                node = studio.current()->addNode(type, data, 1200, 120);
            }
            window->setProperty("selectedNode", node);
            if (s.page == "diff" && studio.current()) {  // make a revision so Compare has something to show
                studio.current()->setNodeSub("venc", "options", "cq", "23");
                studio.current()->save();
            }
            if (s.page == "test" && studio.current()) {
                studio.sceneTest()->setProperty("frames", 60);
                studio.sceneTest()->run(studio.current()->document());
            }
            ++*index;
        });
        timer->start();
    }
    const int rc = app.exec();
    studio.sceneTest()->cancel();
    enginePtr.reset();
    return rc;
}
