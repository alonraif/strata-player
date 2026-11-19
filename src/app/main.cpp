#include <QApplication>
#include <QCommandLineParser>
#include <QPalette>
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
#include "MainWindow.h"

static void applyDarkPalette(QApplication& app) {
    app.setStyle(new AppStyle(QStyleFactory::create("Fusion")));
    QPalette p;
    const QColor bg(30, 32, 36), base(24, 26, 30), text(224, 227, 232), accent(61, 139, 253);
    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(34, 37, 42));
    p.setColor(QPalette::ToolTipBase, QColor(50, 53, 60));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(45, 48, 55));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, QColor(120, 125, 135));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(110, 114, 122));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(110, 114, 122));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(110, 114, 122));
    app.setPalette(p);
}

int main(int argc, char** argv) {
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QCoreApplication::setOrganizationName("LiveU");
    QCoreApplication::setOrganizationDomain("liveu.tv");
    QCoreApplication::setApplicationName("LiveU Player");
    QCoreApplication::setApplicationVersion("0.1.0");
    QApplication app(argc, argv);
    applyDarkPalette(app);

    QCommandLineParser cli;
    cli.setApplicationDescription("LiveU Player - video player and analyzer");
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption shot("screenshot", "Save a PNG of the main window after --quit-after seconds, then quit.", "file");
    QCommandLineOption quitAfter("quit-after", "Quit after this many seconds.", "sec");
    QCommandLineOption noHw("no-hwaccel", "Disable hardware decoding for the opened URL.");
    QCommandLineOption tab("tab", "Initial tab index (0 player, 1 TS, 2 graphs, 3 report).", "n");
    QCommandLineOption record("record-dir", "Start recording into this directory once the source is opened.", "dir");
    cli.addOptions({shot, quitAfter, noHw, tab, record});
    cli.addPositionalArgument("url", "File or URL to open", "[url]");
    cli.process(app);

    MainWindow w;
    w.show();
    if (cli.isSet(tab)) w.setCurrentTab(cli.value(tab).toInt());
    const QStringList pos = cli.positionalArguments();
    if (!pos.isEmpty()) {
        lp::OpenOptions o;
        o.hwaccel = !cli.isSet(noHw);
        w.openSource(pos.first(), &o);
        if (cli.isSet(record)) {
            const QString dir = cli.value(record);
            QTimer::singleShot(2000, &w, [&w, dir] { w.startRecordingTo(dir); });
        }
    }
    if (cli.isSet(quitAfter) || cli.isSet(shot)) {
        double sec = cli.isSet(quitAfter) ? cli.value(quitAfter).toDouble() : 3.0;
        const QString file = cli.value(shot);
        QTimer::singleShot(int(sec * 1000), &app, [&app, &w, file] {
            if (!file.isEmpty()) {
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
    return app.exec();
}
