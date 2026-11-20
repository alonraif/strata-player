#pragma once
// Toast: a non-modal, auto-dismissing notification shown at the bottom-right of a window. Several toasts
// stack upwards. They fade in/out, never take focus, and dismiss on click (or on the action button).
//
//   Toast::show(this, tr("Snapshot saved"), Chip::Kind::Ok);
//   Toast::show(this, tr("Recording stopped"), Chip::Kind::Neutral, 6000, tr("Open folder"), [=] { reveal(); });
//
// The kind sets the leading status glyph and its colour (✓ ▲ ✕ i ●), so the message never relies on colour.
#include <QPointer>
#include <QWidget>
#include <functional>
#include "Chip.h"

class QLabel;
class QPushButton;
class QGraphicsOpacityEffect;
class QVariantAnimation;

class Toast : public QWidget {
    Q_OBJECT
public:
    using QWidget::show;
    // Show a toast over host->window(). ms <= 0 keeps it until clicked. Returns the toast (owned by the window;
    // it deletes itself when dismissed).
    static Toast* show(QWidget* host, const QString& text, Chip::Kind kind = Chip::Kind::Neutral, int ms = 3500,
                       const QString& actionText = {}, std::function<void()> action = {});
    // Dismiss all toasts on host's window immediately.
    static void clear(QWidget* host);

    void dismiss();   // fade out, then delete

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    Toast(QWidget* window, const QString& text, Chip::Kind kind, const QString& actionText, std::function<void()> action);
    static void relayout(QWidget* window);
    static QList<Toast*> stackOf(QWidget* window);
    void fadeTo(qreal target, std::function<void()> done = {});

    Chip::Kind m_kind;
    QLabel* m_glyph = nullptr;
    QLabel* m_text = nullptr;
    QPushButton* m_action = nullptr;
    std::function<void()> m_cb;
    QGraphicsOpacityEffect* m_fx = nullptr;
    QVariantAnimation* m_anim = nullptr;
    bool m_dismissing = false;
    quint64 m_seq = 0;
};
