#include "VideoWidget.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QMimeData>
#include <QOffscreenSurface>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QPainter>
#include <QPaintEvent>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

// ------------------------------------------------------------------ child views

// GL view: uploads the RGBA frame as a texture; overlays drawn with QPainter on top.
class VideoGlView : public QOpenGLWidget, protected QOpenGLFunctions {
public:
    explicit VideoGlView(VideoWidget* host) : QOpenGLWidget(host), m_host(host) {}
    ~VideoGlView() override {
        if (m_prog || m_tex) {
            makeCurrent();
            delete m_tex;
            delete m_prog;
            delete m_vbo;
            delete m_vao;
            doneCurrent();
        }
    }
    bool glOk() const { return m_glOk; }
    void markDirty() { m_texDirty = true; }

protected:
    void initializeGL() override {
        if (!context() || !context()->isValid()) { m_glOk = false; return; }
        initializeOpenGLFunctions();
        m_prog = new QOpenGLShaderProgram;
        const bool core = context()->format().profile() == QSurfaceFormat::CoreProfile;
        const char* hdr = core ? "#version 150\n" : "";
        const char* vsIn = core ? "in" : "attribute";
        const char* vsOut = core ? "out" : "varying";
        const char* fsIn = core ? "in" : "varying";
        QString vs = QString("%1%2 vec2 pos;\n%3 vec2 uv;\nuniform vec4 rect;\n"
                             "void main(){ vec2 p = rect.xy + (pos*0.5+0.5)*rect.zw; gl_Position = vec4(p,0.0,1.0); uv = vec2(pos.x*0.5+0.5, 0.5-pos.y*0.5);}\n")
                         .arg(hdr, vsIn, vsOut);
        QString fs = QString("%1%2 vec2 uv;\nuniform sampler2D tex;\n%3"
                             "void main(){ %4 = vec4(texture2D(tex, uv).rgb, 1.0);}\n")
                         .arg(hdr, fsIn, core ? "out vec4 fragColor;\n#define texture2D texture\n" : "", core ? "fragColor" : "gl_FragColor");
        m_glOk = m_prog->addShaderFromSourceCode(QOpenGLShader::Vertex, vs) && m_prog->addShaderFromSourceCode(QOpenGLShader::Fragment, fs);
        if (m_glOk) {
            m_prog->bindAttributeLocation("pos", 0);
            m_glOk = m_prog->link();
        }
        if (m_glOk) {
            static const GLfloat quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
            m_vao = new QOpenGLVertexArrayObject;
            if (m_vao->create()) m_vao->bind();
            m_vbo = new QOpenGLBuffer(QOpenGLBuffer::VertexBuffer);
            m_vbo->create();
            m_vbo->bind();
            m_vbo->allocate(quad, sizeof(quad));
            m_prog->enableAttributeArray(0);
            m_prog->setAttributeBuffer(0, GL_FLOAT, 0, 2);
            if (m_vao->isCreated()) m_vao->release();
            m_vbo->release();
        }
        if (!m_glOk) qWarning("VideoWidget: GL shader init failed, drawing with QPainter: %s", qPrintable(m_prog->log()));
    }
    void paintGL() override {
        const QRectF area(QPointF(0, 0), QSizeF(size()));
        QPainter p(this);
        const auto& f = m_host->frame();
        if (m_glOk && f) {
            const qreal dpr = devicePixelRatioF();
            const QRectF vr = m_host->videoRect(area.size());
            p.beginNativePainting();
            if (m_texDirty || !m_tex) {
                if (!m_tex || m_texW != f->width || m_texH != f->height) {
                    delete m_tex;
                    m_tex = new QOpenGLTexture(QOpenGLTexture::Target2D);
                    m_tex->setSize(f->width, f->height);
                    m_tex->setFormat(QOpenGLTexture::RGBA8_UNorm);
                    m_tex->setMipLevels(1);
                    m_tex->allocateStorage(QOpenGLTexture::RGBA, QOpenGLTexture::UInt8);
                    m_texW = f->width;
                    m_texH = f->height;
                }
                m_tex->setData(QOpenGLTexture::RGBA, QOpenGLTexture::UInt8, f->rgba.data());
                m_texDirty = false;
            }
            const auto filt = m_host->smooth() ? QOpenGLTexture::Linear : QOpenGLTexture::Nearest;
            m_tex->setMinMagFilters(filt, filt);
            glClearColor(0.04f, 0.04f, 0.05f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            glViewport(0, 0, int(width() * dpr), int(height() * dpr));
            m_prog->bind();
            const float rx = float(vr.x() / width()) * 2.f - 1.f, ry = 1.f - float(vr.bottom() / height()) * 2.f;
            m_prog->setUniformValue("rect", rx, ry, float(vr.width() / width()) * 2.f, float(vr.height() / height()) * 2.f);
            m_prog->setUniformValue("tex", 0);
            m_tex->bind(0);
            if (m_vao->isCreated()) m_vao->bind();
            else {
                m_vbo->bind();
                m_prog->enableAttributeArray(0);
                m_prog->setAttributeBuffer(0, GL_FLOAT, 0, 2);
            }
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            if (m_vao->isCreated()) m_vao->release();
            else m_vbo->release();
            m_tex->release();
            m_prog->release();
            p.endNativePainting();
        } else {
            m_host->paintBackgroundRaster(p, area);
        }
        m_host->paintOverlays(p, area);
    }

private:
    VideoWidget* m_host;
    bool m_glOk = false, m_texDirty = false;
    QOpenGLShaderProgram* m_prog = nullptr;
    QOpenGLTexture* m_tex = nullptr;
    QOpenGLBuffer* m_vbo = nullptr;
    QOpenGLVertexArrayObject* m_vao = nullptr;
    int m_texW = 0, m_texH = 0;
};

// Raster view: QPainter only (no GL anywhere).
class VideoRasterView : public QWidget {
public:
    explicit VideoRasterView(VideoWidget* host) : QWidget(host), m_host(host) {
        setAttribute(Qt::WA_OpaquePaintEvent);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QRectF area(QPointF(0, 0), QSizeF(size()));
        m_host->paintBackgroundRaster(p, area);
        m_host->paintOverlays(p, area);
    }
private:
    VideoWidget* m_host;
};

// ------------------------------------------------------------------ VideoWidget

bool VideoWidget::glAvailable() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    cached = 0;
    if (qEnvironmentVariableIntValue("LP_NO_GL")) return false;
    const QString plat = QGuiApplication::platformName();
    if (plat == "offscreen" || plat == "minimal" || plat == "vnc") return false;
    QOpenGLContext ctx;
    if (!ctx.create()) return false;
    QOffscreenSurface surf;
    surf.setFormat(ctx.format());
    surf.create();
    if (!surf.isValid() || !ctx.makeCurrent(&surf)) return false;
    ctx.doneCurrent();
    cached = 1;
    return true;
}

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
    setMinimumSize(320, 180);
    setAcceptDrops(true);
    setFocusPolicy(Qt::ClickFocus);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    if (glAvailable()) {
        m_gl = new VideoGlView(this);
        m_view = m_gl;
    } else {
        qInfo("VideoWidget: OpenGL unavailable (platform %s), using the QPainter renderer", qPrintable(QGuiApplication::platformName()));
        m_view = new VideoRasterView(this);
    }
    m_view->setAcceptDrops(false);
    lay->addWidget(m_view);
    // Overlay refresh (SCTE countdown) while a badge is active.
    auto* t = new QTimer(this);
    t->setInterval(100);
    connect(t, &QTimer::timeout, this, [this] { if (m_scteActive) refresh(); });
    t->start();
}

VideoWidget::~VideoWidget() = default;

bool VideoWidget::usingGl() const { return m_gl && m_gl->glOk(); }

void VideoWidget::refresh() {
    if (m_view) m_view->update();
}

void VideoWidget::setFrame(std::shared_ptr<const lp::VideoFrame> f) {
    if (!f || f->width <= 0 || f->height <= 0 || f->rgba.size() < size_t(f->width) * f->height * 4) return;
    m_frame = std::move(f);
    m_imgDirty = true;
    if (m_gl) m_gl->markDirty();
    refresh();
}

void VideoWidget::clear() {
    m_frame.reset();
    m_img = QImage();
    m_imgDirty = false;
    m_scteActive = false;
    refresh();
}

QImage VideoWidget::currentImage() const {
    if (!m_frame) return {};
    return QImage(m_frame->rgba.data(), m_frame->width, m_frame->height, m_frame->width * 4, QImage::Format_RGBA8888).copy();
}

QString VideoWidget::scteStateText() const {
    if (!m_scteActive) return {};
    const double el = m_scteClock.elapsed() / 1000.0;
    QString t = m_scteText.isEmpty() ? tr("RETURN") : m_scteText;
    if (m_scteOut) {
        if (m_scteDur > 0) {
            const double rem = m_scteDur - el;
            if (rem <= 0) return {};
            return QString("SCTE-35 OUT %1 (%2 s left of %3 s)").arg(t).arg(rem, 0, 'f', 1).arg(m_scteDur, 0, 'f', 1);
        }
        return QString("SCTE-35 OUT %1").arg(t);
    }
    return el > 6 ? QString() : QString("SCTE-35 %1").arg(t);
}

QRectF VideoWidget::videoRect(const QSizeF& area) const {
    if (!m_frame) return QRectF(QPointF(0, 0), area);
    // display aspect = width * SAR / height (anamorphic sources, e.g. 1440x1080 with SAR 4:3 -> 16:9)
    const double sar = (m_frame->sar > 0.01 && m_frame->sar < 100) ? m_frame->sar : 1.0;
    const double ar = double(m_frame->width) * sar / m_frame->height;
    const double w = area.width(), h = area.height();
    double vw = w, vh = w / ar;
    if (vh > h) {
        vh = h;
        vw = h * ar;
    }
    return QRectF((w - vw) / 2, (h - vh) / 2, vw, vh);
}

void VideoWidget::paintBackgroundRaster(QPainter& p, const QRectF& area) {
    p.fillRect(area, QColor(10, 10, 13));
    if (!m_frame) return;
    if (m_imgDirty || m_img.isNull()) {
        m_img = QImage(m_frame->rgba.data(), m_frame->width, m_frame->height, m_frame->width * 4, QImage::Format_RGBA8888).copy();
        m_imgDirty = false;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_smooth);
    p.drawImage(videoRect(area.size()), m_img);
}

void VideoWidget::paintOverlays(QPainter& p, const QRectF& area) {
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!m_frame) {
        p.setPen(QColor(120, 125, 135));
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 1.4);
        p.setFont(f);
        p.drawText(area, Qt::AlignCenter, m_message.isEmpty() ? tr("No source\nOpen a file, drop one here, or enter a URL") : m_message);
    } else {
        drawOverlays(p, videoRect(area.size()));
    }
}

static void pill(QPainter& p, const QRectF& r, const QColor& bg, const QColor& fg, const QString& text, int flags = Qt::AlignCenter) {
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(r, 4, 4);
    p.setPen(fg);
    p.drawText(r.adjusted(6, 0, -6, 0), flags, text);
}

void VideoWidget::scte35Event(bool out, double durSec, const QString& text) {
    m_scteActive = true;
    m_scteOut = out;
    m_scteDur = durSec;
    m_scteText = text;
    m_scteClock.restart();
    refresh();
}

void VideoWidget::drawOverlays(QPainter& p, const QRectF& vr) {
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSizeF(std::max(9.0, std::min(18.0, vr.height() / 36.0)));
    p.setFont(mono);
    const QFontMetricsF fm(mono);
    const double lh = fm.height() + 6;
    const double m = 8;

    if (m_safe) {
        p.setPen(QPen(QColor(255, 255, 255, 140), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        for (double k : {0.9, 0.8}) {
            double w = vr.width() * k, h = vr.height() * k;
            p.drawRect(QRectF(vr.center().x() - w / 2, vr.center().y() - h / 2, w, h));
        }
    }
    if (m_cross) {
        p.setPen(QPen(QColor(255, 255, 255, 160), 1));
        QPointF c = vr.center();
        p.drawLine(QPointF(c.x() - 14, c.y()), QPointF(c.x() + 14, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - 14), QPointF(c.x(), c.y() + 14));
    }
    if (m_showTc && !m_frame->timecode.empty()) {
        QString tc = QString::fromStdString(m_frame->timecode);
        QRectF r(vr.left() + m, vr.top() + m, fm.horizontalAdvance(tc) + 16, lh);
        pill(p, r, QColor(0, 0, 0, 160), QColor(255, 220, 90), tc);
    }
    if (m_showScte && m_scteActive) {
        double el = m_scteClock.elapsed() / 1000.0;
        QString txt;
        QColor bg;
        if (m_scteOut) {
            if (m_scteDur > 0) {
                double rem = m_scteDur - el;
                if (rem <= 0) { m_scteActive = false; }
                else txt = QString("SCTE-35  OUT  remaining %1 s").arg(rem, 0, 'f', 1);
            } else txt = QString("SCTE-35  OUT  (%1 s)").arg(el, 0, 'f', 0);
            bg = QColor(200, 40, 40, 220);
        } else {
            if (el > 6) m_scteActive = false;
            txt = QString("SCTE-35  %1").arg(m_scteText.isEmpty() ? tr("RETURN") : m_scteText);
            bg = QColor(40, 120, 200, 220);
        }
        if (m_scteActive) {
            QRectF r(0, vr.top() + m, fm.horizontalAdvance(txt) + 20, lh);
            r.moveRight(vr.right() - m);
            pill(p, r, bg, Qt::white, txt);
        }
    }
    if (m_showCc && !m_frame->captionText.empty()) {
        const QStringList lines = QString::fromStdString(m_frame->captionText).split('\n', Qt::SkipEmptyParts);
        double w = 0;
        for (const auto& l : lines) w = std::max(w, fm.horizontalAdvance(l));
        QRectF r(0, 0, w + 24, lines.size() * fm.height() + 12);
        r.moveCenter(QPointF(vr.center().x(), vr.bottom() - vr.height() * 0.1 - r.height() / 2));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 190));
        p.drawRoundedRect(r, 3, 3);
        p.setPen(Qt::white);
        p.drawText(r.adjusted(0, 6, 0, -6), Qt::AlignHCenter | Qt::AlignTop, lines.join('\n'));
    }
    if (m_showFmt && !m_formatText.isEmpty()) {
        QFont f = mono; f.setPointSizeF(mono.pointSizeF() * 0.85); p.setFont(f);
        QFontMetricsF f2(f);
        QRectF r(0, 0, f2.horizontalAdvance(m_formatText) + 16, f2.height() + 6);
        r.moveBottomRight(QPointF(vr.right() - m, vr.bottom() - m));
        pill(p, r, QColor(0, 0, 0, 150), QColor(200, 205, 215), m_formatText);
    }
}

void VideoWidget::mouseDoubleClickEvent(QMouseEvent*) { emit doubleClicked(); }

void VideoWidget::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls() || e->mimeData()->hasText()) e->acceptProposedAction();
}

void VideoWidget::dropEvent(QDropEvent* e) {
    if (e->mimeData()->hasUrls()) {
        const QUrl u = e->mimeData()->urls().value(0);
        emit fileDropped(u.isLocalFile() ? u.toLocalFile() : u.toString());
        e->acceptProposedAction();
    } else if (e->mimeData()->hasText()) {
        emit fileDropped(e->mimeData()->text().trimmed());
        e->acceptProposedAction();
    }
}
