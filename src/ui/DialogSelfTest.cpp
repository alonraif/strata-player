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
#include "widgets/SourcePill.h"
#include <QKeyEvent>
#include <QLineEdit>
#include "widgets/SourcePopover.h"
#include <QComboBox>
#include <QListWidget>
#include "core/NdiLib.h"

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
    {   // NDI page: discovered sources (or the "runtime missing" status) - waits up to 6 s for discovery
        OpenSourceDialog d(w);
        d.show();
        d.setProtocol(streamurl::Proto::Ndi);
        QElapsedTimer t;
        t.start();
        QComboBox* ndiCombo = nullptr;
        for (auto* c : d.findChildren<QComboBox*>())
            if (c->isEditable()) ndiCombo = c;
        while (lp::ndiAvailable() && t.elapsed() < 6000 && (!ndiCombo || ndiCombo->count() == 0)) pump(100);
        pump(1100); // status line timer
        qInfo("selftest-dialogs: open-ndi: %d source(s), url %s", ndiCombo ? ndiCombo->count() : -1, qPrintable(d.url()));
        save(&d, dir, "open-ndi");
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
    if (auto* pill = w->findChild<SourcePill*>()) {   // source popover: look + filter / keyboard / single-open
        const QString oldSrc = pill->source();
        const QString cur = "/Users/demo/Downloads/WhatsApp Video 2026-07-17 at 20.35.51.mp4";
        pill->setHistory(st.value("history").toStringList());
        pill->setSource(cur);
        pill->blockSignals(true);   // the popover still emits; MainWindow must not actually open anything
        auto check = [](bool ok, const char* what) { qInfo("selftest-dialogs: popover %s: %s", what, ok ? "OK" : "FAIL"); };
        auto key = [](QWidget* to, int k) {
            QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier);
            QApplication::sendEvent(to, &e);
        };
        auto type = [](QLineEdit* e, const QString& t) { e->setText(t); emit e->textEdited(t); };
        pill->showPopover();
        if (auto* pop = pill->findChild<SourcePopover*>()) {
            QStringList opened;
            QObject::connect(pop, &SourcePopover::openRequested, pop, [&](const QString& u) { opened << u; });
            save(pop, dir, "source-popover");
            if (lp::ndiAvailable() && pop->ndiList()) { // NDI section fills in from discovery
                QElapsedTimer t;
                t.start();
                while (t.elapsed() < 6000 && pop->ndiList()->count() == 0) pump(100);
                check(pop->ndiList()->count() > 0, "NDI sources listed");
                save(pop, dir, "source-popover-ndi");
            }
            check(pop->visibleRowCount() == 5, "rows (history + current)");
            type(pop->field(), "udp");
            pump(50);
            check(pop->visibleRowCount() == 1, "filter");
            save(pop, dir, "source-popover-filter");
            type(pop->field(), "zzz");
            save(pop, dir, "source-popover-nomatch");
            pop->hide();
            pill->showPopover();
            check(pop->field()->text() == SourcePill::redacted(cur), "reset to current");
            check(pop->visibleRowCount() == 5, "filter cleared on reopen");
            key(pop->field(), Qt::Key_Down);
            key(pop->field(), Qt::Key_Down);
            save(pop, dir, "source-popover-keys");
            key(pop->field(), Qt::Key_Return);
            key(pop->field(), Qt::Key_Return);   // second Enter must not open again
            check(opened == QStringList{"srt://encoder.example.com:9000?mode=caller&latency=120000"}, "Enter opens highlighted row once, real URL");
            opened.clear();
            pill->showPopover();
            type(pop->field(), "rtmp://live.example.com:1935/live/***");   // redacted text of a history entry
            key(pop->field(), Qt::Key_Return);
            check(opened == QStringList{"rtmp://live.example.com:1935/live/streamkey"}, "redacted text maps to real URL");
            opened.clear();
            pill->showPopover();
            type(pop->field(), "udp://@:5000");
            key(pop->field(), Qt::Key_Return);
            check(opened == QStringList{"udp://@:5000"}, "typed URL opens");
            pop->hide();
        } else {
            check(false, "exists");
        }
        pill->blockSignals(false);
        pill->setSource(oldSrc);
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
