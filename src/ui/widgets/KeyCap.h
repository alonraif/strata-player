#pragma once
// KeyCap: a small rounded "kbd" chip showing one key ("Space", "⌘", "K"), painted from theme tokens.
//
//   layout->addWidget(KeyCap::sequence(QKeySequence(Qt::CTRL | Qt::Key_K).toString(QKeySequence::NativeText), parent));
//   layout->addWidget(KeyCap::sequence("1-4", parent));        // free text is allowed too
#include <QStringList>
#include <QWidget>

class QPainter;

class KeyCap : public QWidget {
    Q_OBJECT
public:
    explicit KeyCap(const QString& text, QWidget* parent = nullptr);
    QString text() const { return m_text; }
    void setText(const QString& t);
    // Split a native shortcut string into key names: "Ctrl+Shift+L" -> [Ctrl, Shift, L]; mac glyph strings
    // "⇧⌘L" -> [⇧, ⌘, L]; "Space", "F1" stay whole. "Alt+Shift+1 / 2" style free text is returned as-is.
    static QStringList split(const QString& nativeText);
    // A transparent container with one KeyCap per key (4 px apart). `dim` draws them for a muted context.
    static QWidget* sequence(const QString& nativeText, QWidget* parent = nullptr);

    // Painting primitives shared with item delegates (command palette).
    static int capWidth(const QString& text);
    static void paintCap(QPainter& p, const QRect& r, const QString& text, bool dim = false);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString m_text;
};
