#include <QApplication>
#include <QClipboard>
#include <QCommandLineParser>
#include <QPointer>
#include <QPixmap>
#include <QSurfaceFormat>
#include <QOpenGLWidget>
#include <QProxyStyle>
#include <QStyleFactory>

namespace {
// Fusion, but a left click on a slider groove jumps straight to that position (seek bar).
class AppStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;
    int styleHint(StyleHint hint, const QStyleOption* opt, const QWidget* w, QStyleHintReturn* ret) const override {
        if (hint == QStyle::SH_Slider_AbsoluteSetButtons) return Qt::LeftButton;
        return QProxyStyle::styleHint(hint, opt, w, ret);
    }
};
} // namespace
#include <QTimer>
#include <QScreen>
#include <QDockWidget>
#include <functional>
#include <cstdio>
#include "MainWindow.h"
#include "RemoteDisplay.h"
#include "VideoWidget.h"
#include "DialogSelfTest.h"
#include "MultiviewWindow.h"
#include "theme/Theme.h"
#include <QIcon>
#include <QSettings>

int main(int argc, char** argv) {
#ifdef Q_OS_LINUX
    if (remotedisplay::noDisplay(qEnvironmentVariable("QT_QPA_PLATFORM"), qEnvironmentVariable("DISPLAY"),
                                 qEnvironmentVariable("WAYLAND_DISPLAY"), true)) {
        fprintf(stderr, "No display. To see the player over SSH connect with ssh -X (or -Y); the server needs "
                        "'X11Forwarding yes' in sshd_config and xauth installed; on macOS install XQuartz. "
                        "For headless analysis use strata-cli.\n");
        return 1;
    }
#endif
    // Over SSH X11 forwarding (or LP_REMOTE_DISPLAY=1): software video view, throttled display.
    if (remotedisplay::detectFromEnvironment()) {
        remotedisplay::setActive(true);
        VideoWidget::setRasterOnly(true);
#ifdef Q_OS_LINUX
        if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "xcb");
        qputenv("QT_X11_NO_MITSHM", "1");
#endif
    }
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QCoreApplication::setOrganizationName("LiveU");
    QCoreApplication::setOrganizationDomain("liveu.tv");
    QCoreApplication::setApplicationName("Strata Player");
    QCoreApplication::setApplicationVersion("0.1.0");
    {   // One-time copy of settings saved under the pre-rename name ("LiveU Player"), so the rename keeps them.
        QSettings now;
        if (!now.value("meta/migratedFromLiveUPlayer").toBool()) {
#ifdef Q_OS_DARWIN   // macOS keys native settings by the organization domain (tv.liveu.<app>), like QSettings()
            QSettings old(QCoreApplication::organizationDomain(), QStringLiteral("LiveU Player"));
#else
            QSettings old(QCoreApplication::organizationName(), QStringLiteral("LiveU Player"));
#endif
            for (const QString& k : old.allKeys())
                if (!now.contains(k)) now.setValue(k, old.value(k));
            now.setValue("meta/migratedFromLiveUPlayer", true);
        }
    }
    QApplication app(argc, argv);
    // Fusion (+ click-to-jump sliders) is the base; Theme supplies the palette, fonts and app-wide QSS.
    app.setStyle(new AppStyle(QStyleFactory::create("Fusion")));
    app.setWindowIcon(QIcon(QStringLiteral(":/app/strata-player.png")));
    Theme::registerFonts();
    app.setFont(Theme::font(Theme::FontRole::Body));

    QCommandLineParser cli;
    cli.setApplicationDescription("Strata Player - video player and analyzer");
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption shot("screenshot", "Save a PNG of the main window after --quit-after seconds, then quit.", "file");
    QCommandLineOption quitAfter("quit-after", "Quit after this many seconds.", "sec");
    QCommandLineOption noHw("no-hwaccel", "Disable hardware decoding for the opened URL.");
    QCommandLineOption tab("tab", "Initial tab index (0 player, 1 TS, 2 graphs, 3 report).", "n");
    QCommandLineOption record("record-dir", "Start recording into this directory once the source is opened.", "dir");
    QCommandLineOption selftestMw("selftest-multiwindow", "Self test: open a 2nd window on the same source, close it after 3 s, quit 2 s later.");
    selftestMw.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption selftestPolish("selftest-polish", "Self test: snapshot (file + clipboard), session save/load round trip, shortcuts dialog; arg = output dir.", "dir");
    selftestPolish.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption selftestDialogs("selftest-dialogs", "Self test: open every dialog / the command palette, save PNG grabs to this dir, quit.", "dir");
    selftestDialogs.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption selftestMv("selftest-multiview", "Self test: multiviewer with the positional URLs (up to 4), synced by start; "
                                  "prints per-tile stats and sync spread, saves a composed screenshot, quits.");
    selftestMv.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption mvMode("mv-mode", "Multiviewer self test sync mode: unsynced | start | timecode.", "mode", "start");
    mvMode.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption mvSeconds("mv-seconds", "Multiviewer self test duration.", "sec", "6");
    mvSeconds.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption mvOut("mv-out", "Multiviewer self test screenshot path.", "png", "multiview.png");
    mvOut.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption themeOpt("theme", "UI theme for this run (not saved): dark | light | system.", "mode");
    themeOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption wsOpt("workspace", "Initial workspace for this run: watch | analyze | audio | ts.", "id");
    wsOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption wsResetOpt("workspace-reset", "Rebuild the initial workspace from its preset (deterministic screenshots).");
    wsResetOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption hudOpt("hud-visible", "Keep the transport HUD visible (no auto-hide), e.g. for screenshots.");
    hudOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption selftestFit("selftest-fit", "Self test: print each workspace's minimum window size and whether it fits the screen's available area.");
    selftestFit.setFlags(QCommandLineOption::HiddenFromHelp);
    cli.addOptions({wsOpt, wsResetOpt, hudOpt, themeOpt, shot, quitAfter, noHw, tab, record, selftestMw, selftestPolish, selftestDialogs, selftestMv, mvMode, mvSeconds, mvOut, selftestFit});
    cli.addPositionalArgument("url", "File or URL to open", "[url]");
    cli.process(app);

    // Theme: saved choice (QSettings "ui/theme"), overridable per run with --theme.
    Theme::instance().setMode(cli.isSet(themeOpt) ? Theme::modeFromString(cli.value(themeOpt), Theme::savedMode())
                                                  : Theme::savedMode(),
                              /*persist=*/false);

    if (cli.isSet(selftestMv)) {
        auto* mv = new MultiviewWindow;
        mv->setAttribute(Qt::WA_DeleteOnClose);
        mv->show();
        const QString m = cli.value(mvMode);
        const auto mode = m == "unsynced" ? MultiviewWindow::Unsynced : m == "timecode" ? MultiviewWindow::SyncTimecode : MultiviewWindow::SyncStart;
        mv->runSelfTest(cli.positionalArguments(), mode, cli.value(mvSeconds).toDouble(), cli.value(mvOut));
        const int rc = app.exec();
        for (QWidget* t : QApplication::topLevelWidgets())
            if (qobject_cast<MultiviewWindow*>(t)) delete t;
        return rc;
    }
    // Heap-allocated so it can be closed independently of other windows (File > New window);
    // the app quits when the last window closes (default quitOnLastWindowClosed).
    QPointer<MainWindow> wp(new MainWindow);
    wp->setAttribute(Qt::WA_DeleteOnClose);
    MainWindow& w = *wp;
    w.show();
    if (cli.isSet(wsOpt)) w.setWorkspace(cli.value(wsOpt));
    if (cli.isSet(wsResetOpt)) w.resetWorkspace();
    if (cli.isSet(tab)) w.setCurrentTab(cli.value(tab).toInt());
    if (cli.isSet(hudOpt)) w.setHudPinned(true);
    const QStringList pos = cli.positionalArguments();
    if (!pos.isEmpty()) {
        lp::OpenOptions o;
        o.hwaccel = !cli.isSet(noHw);
        w.openSource(pos.first(), &o);
        if (cli.isSet(record)) {
            const QString dir = cli.value(record);
            QTimer::singleShot(2000, &w, [wp, dir] { if (wp) wp->startRecordingTo(dir); });
        }
    }
    if (cli.isSet(selftestFit)) {
        QTimer::singleShot(1500, &app, [wp] {
            if (!wp) return;
            const QRect avail = wp->screen()->availableGeometry();
            const QRect frame = wp->frameGeometry();
            int bad = 0;
            for (const char* ws : {"watch", "analyze", "audio", "ts"}) {
                wp->setWorkspace(QString::fromLatin1(ws));
                wp->resetWorkspace();
                QCoreApplication::processEvents();
                const QSize m = wp->minimumSizeHint().expandedTo(wp->minimumSize());
                const bool fits = m.width() <= avail.width() && m.height() + 32 <= avail.height();
                bad += !fits;
                qInfo("selftest-fit: %-8s min %dx%d  %s", ws, m.width(), m.height(), fits ? "fits" : "TOO BIG");
                if (qEnvironmentVariableIsSet("LP_FIT_DEBUG")) {
                    for (QDockWidget* d : wp->findChildren<QDockWidget*>())
                        if (d->isVisible()) {
                            const QSize dm = d->minimumSizeHint().expandedTo(d->minimumSize());
                            qInfo("    dock %-14s min %dx%d", qPrintable(d->windowTitle()), dm.width(), dm.height());
                            std::function<void(QWidget*, int)> walk = [&](QWidget* w, int depth) {
                                for (QWidget* c : w->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
                                    if (!c->isVisible()) continue;
                                    const QSize cm = c->minimumSizeHint().expandedTo(c->minimumSize());
                                    if (cm.height() >= 60 || cm.width() >= 200)
                                        qInfo("    %*s%s %s min %dx%d", depth * 2, "", c->metaObject()->className(),
                                              qPrintable(c->objectName()), cm.width(), cm.height());
                                    if (depth < 5) walk(c, depth + 1);
                                }
                            };
                            walk(d, 1);
                        }
                    QWidget* c = wp->centralWidget();
                    const QSize cm = c->minimumSizeHint().expandedTo(c->minimumSize());
                    qInfo("    central min %dx%d", cm.width(), cm.height());
                }
            }
            const bool inside = avail.contains(wp->frameGeometry());
            qInfo("selftest-fit: avail %dx%d+%d+%d frame %dx%d+%d+%d -> %s", avail.width(), avail.height(), avail.x(), avail.y(),
                  frame.width(), frame.height(), frame.x(), frame.y(), inside ? "inside" : "OUTSIDE");
            QCoreApplication::exit(bad || !inside ? 1 : 0);
        });
    }
    if (cli.isSet(selftestPolish)) {
        const QString dir = cli.value(selftestPolish);
        QTimer::singleShot(2500, &app, [wp, dir] {
            if (!wp) return;
            const bool a = wp->snapshot(false);
            const bool b = wp->snapshot(true);
            QString err;
            const bool c = wp->saveSessionTo(dir + "/test.lpsession", &err);
            const bool d = wp->loadSessionFrom(dir + "/test.lpsession", &err);
            qInfo("selftest-polish: snapshot=%d clipboard=%d (clip image %dx%d) sessionSave=%d sessionLoad=%d %s", a, b,
                  QApplication::clipboard()->image().width(), QApplication::clipboard()->image().height(), c, d, qPrintable(err));
            QTimer::singleShot(0, wp, [wp, dir] { wp->showShortcuts(); });
        });
        QTimer::singleShot(3500, &app, [dir] {
            for (QWidget* t : QApplication::topLevelWidgets())
                if (t->isVisible() && t->inherits("ShortcutsDialog")) { t->grab().save(dir + "/shortcuts.png"); t->close(); }
        });
    }
    if (cli.isSet(selftestDialogs)) {
        const QString dir = cli.value(selftestDialogs);
        QTimer::singleShot(800, &app, [wp, dir] { if (wp) runDialogSelfTest(wp, dir); });
    }
    if (cli.isSet(selftestMw)) {
        const QString src = pos.value(0);
        QTimer::singleShot(1000, &app, [wp, src] {
            if (!wp) return;
            MainWindow* w2 = wp->newWindow();
            if (!src.isEmpty()) w2->openSource(src);
            QTimer::singleShot(3000, w2, [w2] { w2->close(); });   // w2 deleted on close
        });
        QTimer::singleShot(6000, &app, [] { QApplication::quit(); });
    }
    if (cli.isSet(quitAfter) || cli.isSet(shot)) {
        double sec = cli.isSet(quitAfter) ? cli.value(quitAfter).toDouble() : 3.0;
        const QString file = cli.value(shot);
        QTimer::singleShot(int(sec * 1000), &app, [&app, wp, file] {
            if (!file.isEmpty() && wp) {
                MainWindow& w = *wp;
                QPixmap pm = w.grab();
                if (!pm.save(file)) qWarning("failed to save screenshot to %s", qPrintable(file));
                if (auto* gl = w.findChild<QOpenGLWidget*>()) {
                    QString f2 = file; f2.replace(".png", "-video.png");
                    gl->grabFramebuffer().save(f2);
                }
            }
            app.quit();
        });
    }
    const int rc = app.exec();
    // Windows still open at quit (e.g. via QApplication::quit()): destroy them while the QApplication is
    // alive so every Player joins its threads before static teardown.
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget* t : tops)
        if (qobject_cast<MainWindow*>(t) || qobject_cast<MultiviewWindow*>(t)) delete t;
    return rc;
}
