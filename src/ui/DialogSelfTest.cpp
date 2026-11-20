#include "DialogSelfTest.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QPixmap>
#include <QSettings>
#include "AboutDialog.h"
#include "OpenSourceDialog.h"
#include "SettingsDialog.h"
#include "ShortcutsDialog.h"
#include "StreamUrl.h"
#include "app/MainWindow.h"
#include "theme/Theme.h"
#include "widgets/CommandPalette.h"

namespace {
void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 20);
}
void save(QWidget* w, const QString& dir, const QString& name) {
    pump(250);
    const QString f = QStringLiteral("%1/%2-%3.png").arg(dir, name, Theme::instance().isDark() ? "dark" : "light");
    if (!w->grab().save(f)) qWarning("selftest-dialogs: cannot save %s", qPrintable(f));
    else qInfo("selftest-dialogs: %s", qPrintable(f));
}
}

void runDialogSelfTest(MainWindow* w, const QString& dir) {
    QDir().mkpath(dir);
    QSettings st;
    const QVariant oldHistory = st.value("history"), oldFavs = st.value("open/favourites");
    st.setValue("history", QStringList{"srt://encoder.example.com:9000?mode=caller&latency=120000", "udp://239.10.1.2:5500?fifo_size=5000000&overrun_nonfatal=1",
                                       "rtmp://live.example.com:1935/live/streamkey", "/Users/demo/captures/field-test-0412.ts"});
    st.setValue("open/favourites", QStringList{"srt://encoder.example.com:9000?mode=caller&latency=120000"});

    {   // Open stream: valid SRT, then invalid
        OpenSourceDialog d(w);
        d.show();
        streamurl::Fields f;
        f.proto = streamurl::Proto::SrtCaller;
        f.host = "encoder.example.com"; f.port = "9000"; f.latencyMs = "200"; f.pass = "correct horse battery";
        d.setFields(f);
        save(&d, dir, "open-srt");
        f.proto = streamurl::Proto::UdpMulticast; f.host = "10.1.2.3"; f.port = "70000"; f.pass.clear();
        d.setFields(f);
        save(&d, dir, "open-invalid");
        d.setProtocol(streamurl::Proto::Rtmp);
        save(&d, dir, "open-rtmp");
    }
    {   // paste detection
        OpenSourceDialog d(w);
        d.show();
        QApplication::clipboard()->setText("udp://@239.5.5.5:6000");
        QMetaObject::invokeMethod(&d, [&d] { d.setProtocol(streamurl::Proto::Custom); });
        save(&d, dir, "open-custom");
    }
    {
        auto* s = SettingsDialog::showSettings(w);
        const char* names[] = {"general", "playback", "recording", "audio", "overlays", "shortcuts"};
        for (int i = 0; i < 6; ++i) { s->setPage(i); save(s, dir, QStringLiteral("settings-") + names[i]); }
        s->hide();
    }
    {
        ShortcutsDialog d(w);
        d.show();
        save(&d, dir, "shortcuts");
        d.setFilter("rec");
        save(&d, dir, "shortcuts-filter");
    }
    {
        AboutDialog d(w);
        d.show();
        save(&d, dir, "about");
    }
    if (auto* pal = w->findChild<CommandPalette*>()) {
        pal->popup(w);
        save(pal, dir, "palette-empty");
        pal->setQuery("rec");
        save(pal, dir, "palette-rec");
        pal->setQuery("ws");
        save(pal, dir, "palette-ws");
        pal->hide();
    }
    if (oldHistory.isValid()) st.setValue("history", oldHistory); else st.remove("history");
    if (oldFavs.isValid()) st.setValue("open/favourites", oldFavs); else st.remove("open/favourites");
    QApplication::quit();
}
