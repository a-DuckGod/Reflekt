// Reflekt Studio entry point.
//   ReflektStudio.exe [--scene <id>] [--page quick|graph|test|library|diff|settings|selftest] [--self-test <dir>]
#include "AiAssistant.h"
#include "CrashHandler.h"
#include "InputMode.h"
#include "Mica.h"
#include "Updater.h"
#include "Studio.h"

#include <reflekt/product_config.h>

#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFont>
#include <QFontDatabase>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include "LocalCommand.h"
#include <QLocalServer>
#include <QLocalSocket>
#include <QMutex>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>
#include <QTranslator>

#include <cmath>
#include <memory>

Q_IMPORT_QML_PLUGIN(Reflekt_UiPlugin)
Q_IMPORT_QML_PLUGIN(ReflektStylePlugin)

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

QString serverName() { return "ReflektStudio-" + qEnvironmentVariable("USERNAME"); }

}  // namespace

int main(int argc, char* argv[]) {
    installCrashHandler();
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(REFLEKT_VENDOR);
    QCoreApplication::setApplicationName(REFLEKT_EDITOR_NAME);
    QCoreApplication::setApplicationVersion(REFLEKT_VERSION);
    QQuickStyle::setStyle("ReflektStyle");  // ui/style: rounded menus, tooltips, dialogs; Basic for the rest
    // Qt's own smooth text: glyphs keep the font's natural shapes and widths. Windows' hinted
    // rendering snapped them to whole pixels, which read squashed and over-sharp in our
    // semibold titles (the user picked this in a side-by-side). Icons keep Windows' hinting
    // (Icon.qml), and text in the zoomable graph uses curve rendering, sharp at any zoom.
    QQuickWindow::setTextRenderType(QQuickWindow::QtTextRendering);
    // Plain Text items start from the application font: the same family as the controls
    // (Theme.fontFamily, which says why this name).
    if (QFontDatabase::hasFamily("Segoe UI Variable")) {
        QFont f = QGuiApplication::font();
        f.setFamily("Segoe UI Variable");
        QGuiApplication::setFont(f);
    }

    QCommandLineParser cli;
    cli.addHelpOption();
    QCommandLineOption sceneOpt("scene", "Open this scene id.", "id");
    QCommandLineOption pageOpt("page", "Start on this page.", "page");
    QCommandLineOption selfTestOpt("self-test", "Render every page to PNG files in <dir> and exit.", "dir");
    // Development: prints the time to the first frame and the memory after 5 idle seconds, then exits.
    QCommandLineOption measureOpt("measure", "Print startup time and idle memory, then exit.");
    measureOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    cli.addOptions({sceneOpt, pageOpt, selfTestOpt, measureOpt});
    cli.process(app);
    const bool measure = cli.isSet(measureOpt);
    const bool screenshots = cli.isSet(selfTestOpt);
    const bool selfTest = screenshots || measure;  // both stay out of the user's settings and running instance
    // The self-test flips theme/language; keep that out of the user's settings.
    if (selfTest) QCoreApplication::setApplicationName(QString(REFLEKT_EDITOR_NAME) + " SelfTest");

    // Single instance: a second launch (e.g. "Open in Reflekt Studio…" from Premiere)
    // hands its scene to the running window instead of opening another one.
    if (!selfTest) {
        QLocalSocket probe;
        probe.connectToServer(serverName());
        if (probe.waitForConnected(300)) {
            studio::allowOtherProcessToComeForward();  // we were started from the front app: pass that on
            probe.write(("open " + cli.value(sceneOpt)).toUtf8());
            probe.flush();
            probe.disconnectFromServer();
            if (probe.state() != QLocalSocket::UnconnectedState) probe.waitForDisconnected(1000);
            return 0;
        }
    }

    g_prevHandler = qInstallMessageHandler(messageHandler);

    // Mica behind the whole window needs a window surface with an alpha channel, and that is
    // decided before the window exists. Off for the screenshot run (it has no real window),
    // with the "mica" setting, with REFLEKT_NO_MICA=1, and before Windows 11 22H2.
    const bool wantMica = !screenshots && QGuiApplication::platformName() == "windows" && !qEnvironmentVariableIsSet("REFLEKT_NO_MICA") &&
                          QSettings().value("mica", true).toBool() && studio::micaSupported();
    if (wantMica) {
        QQuickWindow::setDefaultAlphaBuffer(true);
        // And no redirection surface: that is the opaque (white) GDI bitmap every window has
        // behind its Direct3D content. With it, the transparent parts of the content showed
        // white instead of the backdrop. Qt reads this when it creates the window.
        qputenv("QT_QPA_DISABLE_REDIRECTION_SURFACE", "1");
    }

    QTranslator translator;
    loadLanguage(translator, QSettings().value("language", "en").toString());

    // Studio must outlive the QML scene: the engine (and its bindings on `studio`) goes first.
    auto enginePtr = std::make_unique<QQmlApplicationEngine>();
    QQmlApplicationEngine& engine = *enginePtr;
    Studio studio(&engine);
    studio.setSelfTest(selfTest);
    AiAssistant assistant(studio.system().value("gpus").toList(), studio.usableEncoders(), selfTest);
    engine.rootContext()->setContextProperty("assistant", &assistant);
    qmlRegisterUncreatableType<SceneDoc>("Reflekt.Studio.Backend", 1, 0, "SceneDoc", "from studio");
    qmlRegisterUncreatableType<SceneTest>("Reflekt.Studio.Backend", 1, 0, "SceneTest", "from studio");
    studio::Updater updater("studio");
    if (selfTest) updater.stopAutomaticChecks();  // screenshots and measuring: no network
    engine.rootContext()->setContextProperty("updater", &updater);
    // Update now: close, so the installer can replace our files (finish() starts it; it reopens us).
    QObject::connect(&updater, &studio::Updater::quitRequested, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    studio::InputMode inputMode;
    engine.rootContext()->setContextProperty("inputMode", &inputMode);
    engine.rootContext()->setContextProperty("studio", &studio);
    QObject::connect(&studio, &Studio::languageChangeRequested, &engine, [&](const QString& lang) {
        loadLanguage(translator, lang);
        engine.retranslate();
        studio.applyLanguage();
    });

    engine.loadFromModule("Reflekt.Studio", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (window && QGuiApplication::platformName() == "windows") {
        // Qt sets the window style again when it shows the window (and on some state changes),
        // which drops the bits we add: re-apply them whenever the visibility changes.
        studio::prepareFramelessWindow(window);
        QObject::connect(window, &QWindow::visibilityChanged, window, [window] { studio::prepareFramelessWindow(window); });
    }

    auto applyBackdrop = [&] {
        QString theme = studio.theme();
        bool dark = theme == "dark" || (theme == "system" && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        bool mica = wantMica && enableMica(window, dark);
        if (!mica) setDarkTitleBar(window, dark);
        studio.setMicaActive(mica);
    };
    applyBackdrop();
    QString lastTheme = studio.theme();  // not a function-static: that would capture the theme after it changed
    QObject::connect(&studio, &Studio::settingsChanged, window, [&] {
        if (studio.theme() != lastTheme) { lastTheme = studio.theme(); applyBackdrop(); }
    });
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, window, applyBackdrop);

    QLocalServer server;
    if (!selfTest) {
        QLocalServer::removeServer(serverName());
        server.listen(serverName());
        QObject::connect(&server, &QLocalServer::newConnection, &app, [&] {
            while (QLocalSocket* s = server.nextPendingConnection()) {
                studio::readLocalCommand(s, 65536, [&](const QByteArray& bytes) {
                    QString msg = QString::fromUtf8(bytes);
                    if (msg.startsWith("open ")) {
                        QString id = msg.mid(5).trimmed();
                        if (!id.isEmpty()) studio.openScene(id);
                    }
                    if (window) studio::bringToFront(window);
                });
            }
        });
    }

    if (cli.isSet(sceneOpt)) studio.openScene(cli.value(sceneOpt));
    else studio.restoreTabs();
    if (cli.isSet(pageOpt)) studio.setPage(cli.value(pageOpt));

    if (measure) {
        auto* first = new bool(true);
        QObject::connect(window, &QQuickWindow::frameSwapped, &app, [&, first] {
            if (!*first) return;
            *first = false;
            fprintf(stderr, "startup: first frame %.0f ms after the process started\n", studio::msSinceProcessStart());
            QTimer::singleShot(qEnvironmentVariableIsSet("REFLEKT_MEASURE_MOTION") ? 9000 : 5000, &app, [&] {
                fprintf(stderr, "idle: private %.1f MB, working set %.1f MB\n", studio::privateMemoryMb(), studio::workingSetMb());
                QCoreApplication::exit(0);
            });
        });
        if (studio.docs().isEmpty() && !studio.scenes().isEmpty()) studio.openScene(studio.scenes().first().toMap()["id"].toString());
        studio.setPage(qEnvironmentVariable("REFLEKT_MEASURE_PAGE", "graph"));
        if (const QString theme = qEnvironmentVariable("REFLEKT_MEASURE_THEME"); !theme.isEmpty()) studio.setTheme(theme);
        // REFLEKT_MEASURE_GRAB=file.png: what is on the screen where the window is, three
        // seconds in - the composited result, system backdrop included (grabWindow() on the
        // window itself would return only what Qt drew).
        auto grabScreen = [window](const QString& file) {
            const QRect g = window->frameGeometry(), s = window->screen()->geometry();
            const QImage img = window->screen()->grabWindow(0, g.x() - s.x(), g.y() - s.y(), g.width(), g.height()).toImage();
            img.save(file);
            // The strip between the window edge and the first panel shows the backdrop alone:
            // one flat colour is a solid fill (Mica's look while the window is inactive, or
            // our own flat colour); many colours are the wallpaper showing through Mica.
            const QPoint client = window->geometry().topLeft() - g.topLeft();
            const qreal dpr = img.devicePixelRatio();
            QSet<QRgb> colours;
            for (int y = int((client.y() + 60) * dpr); y < img.height() - int(60 * dpr); y += 3) colours << img.pixel(int((client.x() + 3) * dpr), y);
            fprintf(stderr, "screen capture %s: window %s, backdrop strip has %d colour(s), first #%06x\n", qPrintable(QFileInfo(file).fileName()),
                    window->isActive() ? "active" : "inactive", int(colours.size()), colours.isEmpty() ? 0u : (*colours.begin() & 0xffffff));
        };
        if (const QString grab = qEnvironmentVariable("REFLEKT_MEASURE_GRAB"); !grab.isEmpty()) {
            QTimer::singleShot(2500, window, [window] { window->requestActivate(); });
            QTimer::singleShot(3000, &app, [grabScreen, grab] { grabScreen(grab); });
        }
        // REFLEKT_MEASURE_MOTION=<dir>: frame pacing while pages change, the encoder form opens
        // and the window is resized; with screen captures during and after the resize.
        if (const QString dir = qEnvironmentVariable("REFLEKT_MEASURE_MOTION"); !dir.isEmpty()) {
            struct Rec {
                QMutex m;
                QElapsedTimer clock;
                QString phase;
                QList<QPair<QString, qint64>> frames;  // (phase, ns)
            };
            auto* rec = new Rec;
            rec->clock.start();
            // Stamped on the render thread, right after each present.
            QObject::connect(window, &QQuickWindow::frameSwapped, window, [rec] {
                QMutexLocker lk(&rec->m);
                if (!rec->phase.isEmpty()) rec->frames.append({rec->phase, rec->clock.nsecsElapsed()});
            }, Qt::DirectConnection);
            // Keep the window rendering every refresh while measuring, so a long gap between
            // two frames is a missed refresh and not just nothing to draw.
            QObject::connect(window, &QQuickWindow::frameSwapped, window, [window, rec] {
                if (!rec->phase.isEmpty()) window->update();
            }, Qt::QueuedConnection);
            auto setPhase = [rec, window](const QString& p) {
                QMutexLocker lk(&rec->m);
                rec->phase = p;
                window->update();
            };
            const int w0 = window->width();
            int t = 1500;
            const QStringList pages = {"quick", "library", "graph", "settings", "test", "diff", "library", "quick", "graph", "settings", "graph"};
            for (const QString& p : pages) {  // one phase per change: which page is slow to appear
                QTimer::singleShot(t, &app, [&studio, setPhase, p] { setPhase("to " + p); studio.setPage(p); });
                t += 300;
            }
            QTimer::singleShot(t, &app, [setPhase, window] { setPhase("encoder form"); window->setProperty("selectedNode", "venc"); });
            for (int i = 0; i < 4; ++i) {
                t += 300;
                QTimer::singleShot(t, &app, [window, i] {
                    if (auto* insp = window->findChild<QObject*>("inspector")) insp->setProperty("advancedOpen", i % 2 == 0);
                });
            }
            t += 400;
            QTimer::singleShot(t, &app, [setPhase] { setPhase("window resize"); });
            for (int ms = 0; ms <= 1000; ms += 5)  // 300 px narrower and back, like a drag of the edge
                QTimer::singleShot(t + ms, Qt::PreciseTimer, &app, [window, w0, ms] { window->setWidth(w0 - int(150 * (1 - std::cos(ms / 1000.0 * 6.28318)))); });
            QTimer::singleShot(t + 500, &app, [grabScreen, dir] { grabScreen(dir + "/resize-mid.png"); });
            t += 1300;
            QTimer::singleShot(t, &app, [grabScreen, dir] { grabScreen(dir + "/resize-after.png"); });
            QTimer::singleShot(t + 100, &app, [rec, window] {
                QMutexLocker lk(&rec->m);
                rec->phase.clear();
                const double period = 1000.0 / window->screen()->refreshRate();
                fprintf(stderr, "motion: display %.0f Hz, %.2f ms per refresh\n", window->screen()->refreshRate(), period);
                QStringList order;
                QHash<QString, QList<double>> gaps;
                for (int i = 1; i < rec->frames.size(); ++i) {
                    if (rec->frames[i].first != rec->frames[i - 1].first) continue;
                    if (!order.contains(rec->frames[i].first)) order << rec->frames[i].first;
                    gaps[rec->frames[i].first] << (rec->frames[i].second - rec->frames[i - 1].second) / 1e6;
                }
                for (const QString& phase : order) {
                    QList<double> g = gaps[phase];
                    std::sort(g.begin(), g.end());
                    int missed = 0, late = 0;
                    for (double v : g)
                        if (v > 1.5 * period) { ++late; missed += int(std::lround(v / period)) - 1; }
                    fprintf(stderr, "motion: %-13s %4d frames, median %.2f ms, 99%% %.2f ms, worst %.1f ms; %d late frame(s), %d refresh(es) missed of %d\n",
                            qPrintable(phase), int(g.size()), g[g.size() / 2], g[int(g.size() * 0.99)], g.last(), late, missed, int(g.size()) + missed);
                }
            });
        }
    }
    if (screenshots) {
        // Render each page into PNGs for visual review; exit code = number of QML warnings.
        const QString dir = cli.value(selfTestOpt);
        QDir().mkpath(dir);
        // REFLEKT_SELFTEST_SIZE=1280x800: the window a 150% display leaves room for.
        const QStringList size = qEnvironmentVariable("REFLEKT_SELFTEST_SIZE", "1600x960").split('x');
        window->resize(size.value(0).toInt(), size.value(1).toInt());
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
                             {"graph", "dark", "15-network-dark", "+output.network"},
                             {"quick", "light", "16-keyboard-focus-light", "!tab"},
                             {"graph", "light", "17-sidebar-rename-light", "!rename"},
                             {"graph", "light", "18-sidebar-rename-closed-light", "!tab"},
                             {"graph", "light", "19-graph-encoder-advanced-light", "venc"},
                             {"graph", "dark", "20-graph-encoder-advanced-dark", "venc"},
                             {"graph", "dark", "21-graph-audio-encoder-dark", "aenc"},
                             {"test", "dark", "22-scenetest-dark"}, {"settings", "dark", "23-settings-dark"},
                             {"diff", "dark", "24-diff-dark"},
                             {"quick", "light", "25-palette-light", "!palette"}, {"quick", "dark", "26-palette-search-dark", "!palette:you"},
                             {"quick", "light", "27-rail-light", "!rail"}, {"library", "dark", "28-rail-dark", "!rail"},
                             {"home", "light", "29-home-light"}, {"home", "dark", "30-home-dark"},
                             {"home", "light", "31-home-light-tr", "", "tr"},
                             {"quick", "light", "32-welcome-1-light", "!welcome:0"}, {"quick", "dark", "33-welcome-2-dark", "!welcome:1"},
                             {"quick", "light", "34-welcome-3-light", "!welcome:2"},
                             {"home", "light", "35-assistant-question-light", "!assistant:question"},
                             {"quick", "dark", "36-assistant-done-dark", "!assistant:done"},
                             {"quick", "light", "37-quick-details-light", "!details"},
                             {"home", "light", "38-assistant-draft-light", "!assistant:done"},
                             {"home", "dark", "39-assistant-draft-more-dark", "!assistant:done+more"},
                             {"quick", "light", "40-new-menu-light", "!menu"},
                             {"quick", "light", "41-quick-more-options-light", "!more"},
                             {"quick", "dark", "42-quick-more-options-dark", "!more"},
                             {"selftest", "light", "45-selftest-light"},
                             {"selftest", "dark", "46-selftest-running-dark", "!selfcheck:running"},
                             {"selftest", "light", "47-selftest-done-light-tr", "!selfcheck:done", "tr"},
                             {"selftest", "dark", "48-selftest-done-dark", "!selfcheck:done"},
                             // last: the update controls stay up once shown
                             {"settings", "light", "43-settings-update-available-light", "!update:available"},
                             {"quick", "dark", "44-update-ready-dark", "!update:ready"}};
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
                window->setProperty("sidebarCollapsed", false);  // stored: leave the next run (and --measure) expanded
                fprintf(stderr, "self-test: %d QML/Qt warnings\n", g_qmlProblems);
                QCoreApplication::exit(g_qmlProblems);
                return;
            }
            const Shot& s = shots[*index];
            studio.setTheme(s.theme);
            if (studio.language() != (s.lang.isEmpty() ? "en" : s.lang)) studio.setLanguage(s.lang.isEmpty() ? "en" : s.lang);
            studio.setPage(s.page);
            QString node = s.node;
            window->setProperty("sidebarCollapsed", node == "!rail");
            QMetaObject::invokeMethod(window, "closePalette");
            QMetaObject::invokeMethod(window, "closeWelcome");
            QMetaObject::invokeMethod(window, "closeMenus");
            window->setProperty("detailsOpen", node == "!details");
            window->setProperty("quickMoreForced", node == "!more");
            if (node == "!more") node.clear();
            if (node == "!menu") {
                node.clear();
                QTimer::singleShot(150, window, [window] { QMetaObject::invokeMethod(window, "openNewMenu"); });
            }
            if (node == "!details") node.clear();
            if (node.startsWith("!update")) {  // as when a new version waits, without a check
                updater.setPreview(node.section(':', 1), "9.9.9");
                node.clear();
                if (s.page == "settings")  // down to the Updates section
                    QTimer::singleShot(400, window, [window] {
                        if (auto* sv = window->findChild<QObject*>("settingsScroll"))
                            if (auto* f = sv->property("contentItem").value<QObject*>())
                                f->setProperty("contentY", qMax(0.0, f->property("contentHeight").toDouble() - f->property("height").toDouble()));
                    });
            }
            if (node.startsWith("!selfcheck")) {  // the Self-test page mid-run or done, nothing run
                studio.selfCheck()->preview(node.section(':', 1));
                node.clear();
            }
            if (node.startsWith("!welcome")) {  // the first-run introduction at a step
                const int step = node.section(':', 1).toInt();
                node.clear();
                QTimer::singleShot(150, window, [window, step] { QMetaObject::invokeMethod(window, "openWelcome", Q_ARG(QVariant, step)); });
            }
            if (node.startsWith("!assistant")) {  // the assistant in a canned state, no network
                QMetaObject::invokeMethod(window, "assistantDemo", Q_ARG(QVariant, node.section(':', 1)));
                node.clear();
            } else if (node.isEmpty() || !node.startsWith('!')) {
                QMetaObject::invokeMethod(&assistant, "reset");
            }
            if (node == "!rail") node.clear();
            if (node.startsWith("!palette")) {  // the command palette, empty or with a search typed
                const QString typed = node.section(':', 1);
                node.clear();
                QTimer::singleShot(150, window, [window, typed] { QMetaObject::invokeMethod(window, "openPalette", Q_ARG(QVariant, typed)); });
            }
            if (node == "!tab") {  // keyboard navigation: the focus ring should follow
                node.clear();
                for (int t = 0; t < 7; ++t) {
                    QKeyEvent press(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier), release(QEvent::KeyRelease, Qt::Key_Tab, Qt::NoModifier);
                    QGuiApplication::sendEvent(window, &press);
                    QGuiApplication::sendEvent(window, &release);
                }
            }
            if (node == "!rename") {  // the scene list's rename field: it must fit its row
                node.clear();
                if (auto* side = window->findChild<QObject*>("sidebar"); side && !studio.scenes().isEmpty())
                    side->setProperty("renaming", studio.scenes().first().toMap()["id"].toString());
            }
            if (node.startsWith('+') && studio.current()) {  // add a node of that type and select it
                const QString type = node.mid(1);
                QVariantMap data = type == "postprocess"
                    ? QVariantMap{{"command", "\"C:\\Tools\\notify.exe\" \"{output_path}\""}}
                    : QVariantMap{{"url", "srt://127.0.0.1:9000"}, {"protocolOptions", QVariantMap{{"latency", "200000"}}}};
                node = studio.current()->addNode(type, data, 1200, 120);
            }
            window->setProperty("selectedNode", node);
            if (auto* insp = window->findChild<QObject*>("inspector")) {
                insp->setProperty("advancedOpen", false);
                if (s.file.contains("advanced")) QTimer::singleShot(300, insp, [insp] { QMetaObject::invokeMethod(insp, "revealAdvanced"); });
            }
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
    // An update the user asked for, or one that installs when Reflekt closes (Settings).
    if (!selfTest) updater.finish();
    return rc;
}
