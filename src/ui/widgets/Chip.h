#pragma once
// Chip: a small status pill (optional glyph or icon + text) coloured by a semantic Kind.
//
//   auto* c = new Chip(tr("LIVE"), Chip::Kind::Live);      // solid red, white text
//   c->setGlyph(Theme::statusGlyph(Theme::Status::Ok));     // always pair colour with a glyph/icon
//   c->setClickable(true); connect(c, &Chip::clicked, ...);
//
// For pills painted inside other widgets (video overlays, timelines) use the static Chip::paint(), which uses
// exactly the same metrics and colours. Pass onVideo = true when painting over the video well: neutral chips
// then get a translucent black background and the dark token set is used in both themes.
#include <QColor>
#include <QRectF>
#include <QWidget>

class QPainter;

class Chip : public QWidget {
    Q_OBJECT
    Q_PROPERTY(QString text READ text WRITE setText)
public:
    enum class Kind { Neutral, Accent, Ok, Warn, Err, Info, Live, Rec };
    Q_ENUM(Kind)

    struct Colors { QColor bg, fg, border; };
    // Colours for a kind in the current theme (onVideo: over the video well, theme-independent).
    static Colors colors(Kind k, bool onVideo = false);

    explicit Chip(QWidget* parent = nullptr);
    Chip(const QString& text, Kind kind = Kind::Neutral, QWidget* parent = nullptr);

    QString text() const { return m_text; }
    void setText(const QString& t);
    Kind kind() const { return m_kind; }
    void setKind(Kind k);
    // Leading glyph (e.g. "●", "✓"); clears any icon.
    void setGlyph(const QString& g);
    // Leading Lucide icon (tinted with the chip's text colour); clears any glyph.
    void setIconName(const QString& name);
    // Clickable chips show a hover state, take keyboard focus and emit clicked().
    void setClickable(bool on);
    bool isClickable() const { return m_clickable; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

    // Size of a pill for the given content/font (height = font height + 2*4 px).
    static QSizeF sizeFor(const QString& text, const QString& glyph, const QFont& font, bool hasIcon = false);
    // Paint a pill with its top-left at `topLeft`; returns the rect it occupies. `font` defaults to Caption
    // semibold. `iconName` (optional) draws a Lucide icon instead of a glyph.
    static QRectF paint(QPainter& p, const QPointF& topLeft, const QString& text, Kind kind,
                        const QString& glyph = {}, bool onVideo = false, const QFont* font = nullptr,
                        const QString& iconName = {});
    // Paint into a given rect (content centred). Used by the widget itself.
    static void paintIn(QPainter& p, const QRectF& r, const QString& text, Kind kind, const QString& glyph,
                        bool onVideo, const QFont& font, const QString& iconName = {}, bool hover = false);
    static QFont defaultFont();

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    void refresh();
    QString m_text, m_glyph, m_icon;
    Kind m_kind = Kind::Neutral;
    bool m_clickable = false, m_hover = false;
};
