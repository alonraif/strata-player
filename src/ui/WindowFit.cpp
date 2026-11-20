#include "WindowFit.h"

#include <QEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <algorithm>

namespace WindowFit {

namespace {
QScreen* screenOf(QWidget* w) {
    if (QScreen* s = w->screen()) return s;
    return QGuiApplication::primaryScreen();
}

// Native frame extents (title bar etc.). Before the first show they're unknown; assume a typical title bar.
QMargins frameMargins(QWidget* w) {
    const QRect fg = w->frameGeometry(), g = w->geometry();
    QMargins m(g.left() - fg.left(), g.top() - fg.top(), fg.right() - g.right(), fg.bottom() - g.bottom());
    if (!w->isVisible() || (m.top() == 0 && !w->isFullScreen() && !(w->windowFlags() & Qt::FramelessWindowHint)))
        m.setTop(std::max(m.top(), 32));
    return m;
}

class Watcher : public QObject {
public:
    explicit Watcher(QWidget* w) : QObject(w), m_w(w) { w->installEventFilter(this); }

    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == m_w && e->type() == QEvent::Show && !m_shown) {
            m_shown = true;
            // Frame size is only known once the native window exists; re-clamp right after it's mapped.
            QTimer::singleShot(0, this, [this] { refit(); hookScreen(); });
        }
        return false;
    }

private:
    void refit() {
        if (!m_w) return;
        if (m_w->isFullScreen() || m_w->isMaximized() || m_w->isMinimized()) return;
        clampToScreen(m_w);
    }
    void hookScreen() {
        if (!m_w || !m_w->windowHandle()) return;
        connect(m_w->windowHandle(), &QWindow::screenChanged, this, [this](QScreen*) { watchScreen(); refit(); });
        watchScreen();
    }
    void watchScreen() {
        if (m_screenConn) disconnect(m_screenConn);
        if (QScreen* s = m_w ? screenOf(m_w) : nullptr)
            m_screenConn = connect(s, &QScreen::availableGeometryChanged, this, [this](const QRect&) { refit(); });
    }

    QPointer<QWidget> m_w;
    QMetaObject::Connection m_screenConn;
    bool m_shown = false;
};
} // namespace

QSize defaultSize(QScreen* screen, QSize preferred, double fraction) {
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return preferred;
    const QRect a = screen->availableGeometry();
    return {std::min(preferred.width(), int(a.width() * fraction)),
            std::min(preferred.height(), int(a.height() * fraction))};
}

void clampToScreen(QWidget* w, bool center) {
    if (!w) return;
    QScreen* s = screenOf(w);
    if (!s) return;
    const QRect avail = s->availableGeometry();
    const QMargins fm = frameMargins(w);
    // Largest client size that fits with the frame; never below the widget's own minimum (if that's larger
    // than the screen we still keep the title bar reachable by pinning the top-left).
    const QSize maxClient(avail.width() - fm.left() - fm.right(), avail.height() - fm.top() - fm.bottom());
    QSize sz = w->size().boundedTo(maxClient).expandedTo(w->minimumSize());
    if (sz != w->size()) w->resize(sz);

    QRect frame(w->pos(), QSize(sz.width() + fm.left() + fm.right(), sz.height() + fm.top() + fm.bottom()));
    if (center || !avail.intersects(frame)) frame.moveCenter(avail.center());
    if (frame.right() > avail.right()) frame.moveRight(avail.right());
    if (frame.bottom() > avail.bottom()) frame.moveBottom(avail.bottom());
    if (frame.left() < avail.left()) frame.moveLeft(avail.left());
    if (frame.top() < avail.top()) frame.moveTop(avail.top());
    if (frame.topLeft() != w->pos()) w->move(frame.topLeft());   // QWidget::move() positions the frame
}

void install(QWidget* w) {
    if (w) new Watcher(w);
}

} // namespace WindowFit
