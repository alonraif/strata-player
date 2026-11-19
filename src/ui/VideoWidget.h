#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QString>
#include <memory>
#include "core/Frames.h"

class QOpenGLShaderProgram;
class QOpenGLTexture;
class QOpenGLBuffer;
class QOpenGLVertexArrayObject;

// Video display: RGBA texture upload via OpenGL with aspect-correct letterboxing, overlays by QPainter.
// Falls back to QPainter+QImage if the GL pipeline cannot be initialised (or LP_NO_GL=1).
class VideoWidget : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT
public:
    explicit VideoWidget(QWidget* parent = nullptr);
    ~VideoWidget() override;

    void setFrame(std::shared_ptr<const lp::VideoFrame> f);
    void clear();
    void setFormatText(const QString& s) { m_formatText = s; update(); }
    // SCTE-35: out=true starts a break (durSec<=0: unknown duration); out=false = return/other (badge fades).
    void scte35Event(bool out, double durSec, const QString& text);
    void setMessage(const QString& m) { m_message = m; update(); }

    void setShowTimecode(bool v) { m_showTc = v; update(); }
    void setShowCaptions(bool v) { m_showCc = v; update(); }
    void setShowFormat(bool v) { m_showFmt = v; update(); }
    void setShowScte(bool v) { m_showScte = v; update(); }
    void setSafeArea(bool v) { m_safe = v; update(); }
    void setCenterCross(bool v) { m_cross = v; update(); }
    void setSmooth(bool v) { m_smooth = v; update(); }
    bool showTimecode() const { return m_showTc; }
    bool showCaptions() const { return m_showCc; }
    bool showFormat() const { return m_showFmt; }
    bool showScte() const { return m_showScte; }
    bool safeArea() const { return m_safe; }
    bool centerCross() const { return m_cross; }
    bool usingGl() const { return m_glOk; }
    QImage currentImage() const;

signals:
    void doubleClicked();
    void fileDropped(const QString& url);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    QRectF videoRect() const;
    void drawOverlays(QPainter& p, const QRectF& vr);

    std::shared_ptr<const lp::VideoFrame> m_frame;
    bool m_texDirty = false;
    bool m_glOk = false, m_glTried = false;
    QOpenGLShaderProgram* m_prog = nullptr;
    QOpenGLTexture* m_tex = nullptr;
    QOpenGLBuffer* m_vbo = nullptr;
    QOpenGLVertexArrayObject* m_vao = nullptr;
    int m_texW = 0, m_texH = 0;
    QImage m_img;   // fallback path
    QString m_formatText, m_message;
    bool m_showTc = true, m_showCc = true, m_showFmt = true, m_showScte = true, m_safe = false, m_cross = false, m_smooth = true;

    // SCTE-35 badge state
    bool m_scteActive = false, m_scteOut = false;
    double m_scteDur = 0;
    QString m_scteText;
    QElapsedTimer m_scteClock;
};
