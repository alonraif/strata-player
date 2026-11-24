#include "VideoWidget.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontDatabase>
#include <QFileInfo>
#include <functional>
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
#include <QLabel>
#include <QPushButton>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <cmath>
#include "theme/Format.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/Chip.h"
#include "widgets/SourcePill.h"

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
            const QColor bg = Theme::plotTokens().bg0;
            glClearColor(bg.redF(), bg.greenF(), bg.blueF(), 1.f);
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

// ------------------------------------------------------------------ empty state

namespace {
const QColor kOnVideoFg(0xe9, 0xeb, 0xee);

// One clickable "recent source" row: icon, short name, muted detail.
class RecentRow : public QWidget {
public:
    RecentRow(const QString& url, std::function<void(const QString&)> cb, QWidget* parent)
        : QWidget(parent), m_url(url), m_cb(std::move(cb)) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        const QString proto = SourcePill::protocol(url);
        const bool file = proto == QLatin1String("FILE");
        setToolTip(SourcePill::redacted(url));
        setAccessibleName(VideoWidget::tr("Open %1").arg(SourcePill::shortName(url)));
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(Theme::s2, Theme::s1 + 2, Theme::s2, Theme::s1 + 2);
        h->setSpacing(Theme::s2);
        auto* ic = new QLabel;
        ic->setPixmap(Icons::pixmap(file ? QStringLiteral("file-video") : QStringLiteral("radio"), Theme::iconSm,
                                    Theme::plotTokens().plotFgDim, devicePixelRatioF()));
        auto* name = new QLabel(SourcePill::shortName(url));
        name->setObjectName(QStringLiteral("evName"));
        const QString detail = file ? QFileInfo(url).absolutePath() : proto;
        auto* det = new QLabel(QFontMetrics(Theme::font(Theme::FontRole::Caption)).elidedText(detail, Qt::ElideMiddle, 200));
        det->setObjectName(QStringLiteral("evDetail"));
        h->addWidget(ic);
        h->addWidget(name, 1);
        h->addWidget(det);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!underMouse() && !hasFocus()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(hasFocus() ? QPen(Theme::plotTokens().accent, 1.5) : QPen(Qt::NoPen));
        p.setBrush(Theme::onVideo(underMouse() ? 0.09 : 0.04));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), Theme::rMd, Theme::rMd);
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverLeave) update();
        return QWidget::event(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && m_cb) m_cb(m_url);
    }
    void keyPressEvent(QKeyEvent* e) override {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) && m_cb) { m_cb(m_url); return; }
        QWidget::keyPressEvent(e);
    }
    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    QString m_url;
    std::function<void(const QString&)> m_cb;
};
} // namespace

// Drop target shown over the (black) video well when nothing is open. Uses the dark "on video" palette in both
// themes, like the rest of the video surface.
class VideoEmptyState : public QWidget {
public:
    explicit VideoEmptyState(VideoWidget* host) : QWidget(host), m_host(host) {
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(Theme::s5, Theme::s5, Theme::s5, Theme::s5);
        outer->addStretch(3);
        m_card = new QWidget(this);
        m_card->setFixedWidth(440);
        auto* v = new QVBoxLayout(m_card);
        v->setContentsMargins(Theme::s6, Theme::s6, Theme::s6, Theme::s5);
        v->setSpacing(Theme::s2);
        m_icon = new QLabel;
        m_icon->setAlignment(Qt::AlignCenter);
        auto* title = new QLabel(VideoWidget::tr("Drop a file or stream URL here"));
        title->setObjectName(QStringLiteral("evTitle"));
        title->setAlignment(Qt::AlignCenter);
        title->setFont(Theme::font(Theme::FontRole::Title));
        auto* sub = new QLabel(VideoWidget::tr("TS, MP4, MOV, MXF, MKV files · SRT, UDP, RTP, RTMP, RTSP, HLS, NDI streams"));
        sub->setObjectName(QStringLiteral("evSub"));
        sub->setAlignment(Qt::AlignCenter);
        sub->setWordWrap(true);
        auto* btns = new QHBoxLayout;
        btns->setSpacing(Theme::s2);
        auto* openFile = new QPushButton(Icons::get(QStringLiteral("folder-open"), Icons::Role::OnAccent), VideoWidget::tr("Open file…"));
        openFile->setProperty("variant", "primary");
        openFile->setToolTip(VideoWidget::tr("Open a media file (Ctrl+O)"));
        auto* openStream = new QPushButton(Icons::get(QStringLiteral("radio"), Icons::Role::OnVideo), VideoWidget::tr("Open stream…"));
        openStream->setObjectName(QStringLiteral("evSecondary"));
        openStream->setToolTip(VideoWidget::tr("Open a network stream (Ctrl+L)"));
        for (auto* b : {openFile, openStream}) { b->setCursor(Qt::PointingHandCursor); b->setMinimumHeight(Theme::controlHeight + 4); }
        btns->addStretch(1);
        btns->addWidget(openFile);
        btns->addWidget(openStream);
        btns->addStretch(1);
        v->addWidget(m_icon);
        v->addSpacing(Theme::s1);
        v->addWidget(title);
        v->addWidget(sub);
        v->addSpacing(Theme::s3);
        v->addLayout(btns);
        m_recentHeader = new QLabel(VideoWidget::tr("RECENT"));
        m_recentHeader->setObjectName(QStringLiteral("evHeader"));
        v->addSpacing(Theme::s4);
        v->addWidget(m_recentHeader);
        m_recentBox = new QVBoxLayout;
        m_recentBox->setSpacing(0);
        v->addLayout(m_recentBox);
        auto* row = new QHBoxLayout;
        row->addStretch(1);
        row->addWidget(m_card, 0);
        row->addStretch(1);
        outer->addLayout(row);
        outer->addStretch(4);
        QObject::connect(openFile, &QPushButton::clicked, host, &VideoWidget::openFileRequested);
        QObject::connect(openStream, &QPushButton::clicked, host, &VideoWidget::openStreamRequested);
        restyle();
        QObject::connect(&Theme::instance(), &Theme::changed, this, [this] { restyle(); });
    }

    void setRecent(const QStringList& urls) {
        while (QLayoutItem* it = m_recentBox->takeAt(0)) { delete it->widget(); delete it; }
        int n = 0;
        for (const QString& u : urls) {
            if (n >= 5) break;
            if (u.trimmed().isEmpty()) continue;
            m_recentBox->addWidget(new RecentRow(u, [this](const QString& url) { emit m_host->recentSourceActivated(url); }, m_card));
            ++n;
        }
        m_recentHeader->setVisible(n > 0);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(m_card->geometry()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(Theme::onVideo(0.18), 1.5, Qt::DashLine));
        p.setBrush(Theme::onVideo(0.02));
        p.drawRoundedRect(r, Theme::rLg + 4, Theme::rLg + 4);
    }

private:
    void restyle() {
        const Theme::Tokens& pt = Theme::plotTokens();
        m_icon->setPixmap(Icons::pixmap(QStringLiteral("monitor-play"), 56, pt.plotFgDim, devicePixelRatioF()));
        setStyleSheet(QStringLiteral(
            "QLabel#evTitle { color: %1; } QLabel#evSub { color: %2; } QLabel#evName { color: %1; }"
            "QLabel#evDetail { color: %2; font-size: 11px; }"
            "QLabel#evHeader { color: %2; font-size: 11px; font-weight: 600; padding-left: 8px; }"
            "QPushButton#evSecondary { background: %4; color: %1; border: 1px solid %5;"
            "  border-radius: 6px; padding: 4px 14px; }"
            "QPushButton#evSecondary:hover { background: %6; }"
            "QPushButton#evSecondary:focus { border-color: %3; }")
                          .arg(pt.plotFg.name(), pt.plotFgDim.name(), pt.accent.name(), Theme::css(Theme::onVideo(0.08)),
                               Theme::css(Theme::onVideo(0.20)), Theme::css(Theme::onVideo(0.14))));
    }

    VideoWidget* m_host;
    QWidget* m_card = nullptr;
    QLabel* m_icon = nullptr;
    QLabel* m_recentHeader = nullptr;
    QVBoxLayout* m_recentBox = nullptr;
};

// ------------------------------------------------------------------ VideoWidget

static bool g_rasterOnly = false;
void VideoWidget::setRasterOnly(bool on) { g_rasterOnly = on; }

bool VideoWidget::glAvailable() {
    if (g_rasterOnly) return false;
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
    setAccessibleName(tr("Video"));
    setAccessibleDescription(tr("Video output with timecode, caption, format and SCTE-35 overlays"));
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
    m_osdTimer = new QTimer(this);
    m_osdTimer->setInterval(33);
    connect(m_osdTimer, &QTimer::timeout, this, [this] {
        if (m_osdClock.elapsed() > 1000) { m_osdActive = false; m_osdTimer->stop(); }
        refresh();
    });
}

void VideoWidget::setMessage(const QString& m) {
    m_message = m;
    updateEmptyState();
    refresh();
}

void VideoWidget::showOsd(const QString& iconName, const QString& text) {
    m_osdIcon = iconName;
    m_osdText = text;
    m_osdClock.restart();
    m_osdActive = true;
    m_osdTimer->start();
    refresh();
}

void VideoWidget::setEmptyStateEnabled(bool on) {
    m_emptyEnabled = on;
    if (on && !m_empty) {
        m_empty = new VideoEmptyState(this);
        m_empty->setGeometry(rect());
    }
    updateEmptyState();
}

void VideoWidget::setRecentSources(const QStringList& urls) {
    if (m_empty) m_empty->setRecent(urls);
}

void VideoWidget::updateEmptyState() {
    if (!m_empty) return;
    const bool show = m_emptyEnabled && !m_frame && m_message.isEmpty();
    if (show) {
        m_empty->setGeometry(rect());
        m_empty->raise();
    }
    m_empty->setVisible(show);
}

void VideoWidget::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    if (m_empty) m_empty->setGeometry(rect());
}


VideoWidget::~VideoWidget() = default;

bool VideoWidget::usingGl() const { return m_gl && m_gl->glOk(); }

void VideoWidget::refresh() {
    if (m_view) m_view->update();
}

void VideoWidget::setFrame(std::shared_ptr<const lp::VideoFrame> f) {
    if (!f || f->width <= 0 || f->height <= 0 || f->rgba.size() < size_t(f->width) * f->height * 4) return;
    const bool first = !m_frame;
    m_frame = std::move(f);
    m_imgDirty = true;
    if (first) updateEmptyState();
    if (m_gl) m_gl->markDirty();
    refresh();
}

void VideoWidget::clear() {
    m_frame.reset();
    m_img = QImage();
    m_imgDirty = false;
    m_scteActive = false;
    updateEmptyState();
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
    p.fillRect(area, Theme::plotTokens().bg0);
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
        if (!(m_empty && m_empty->isVisible())) {
            const Theme::Tokens& pt = Theme::plotTokens();
            QString text = m_message;
            if (text.isEmpty()) text = tr("No source\nOpen a file, drop one here, or enter a URL");
            const bool err = text.startsWith(tr("Error")) || text.startsWith(tr("Failed"));
            const QString icon = err ? QStringLiteral("circle-x") : m_message.isEmpty() ? QStringLiteral("monitor-play")
                                     : text.startsWith(tr("End")) ? QStringLiteral("square") : QStringLiteral("radio");
            const int ip = 40;
            p.setFont(Theme::font(Theme::FontRole::Title));
            const QRectF tr0 = area.adjusted(Theme::s5, area.height() / 2 + 4, -Theme::s5, 0);
            p.drawPixmap(QPointF(area.center().x() - ip / 2.0, area.center().y() - ip - 8),
                         Icons::pixmap(icon, ip, err ? pt.err : pt.plotFgDim, p.device() ? p.device()->devicePixelRatioF() : 1.0));
            p.setPen(err ? pt.plotFg : pt.plotFgDim);
            p.drawText(tr0, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text);
        }
    } else {
        drawOverlays(p, videoRect(area.size()));
    }
    if (m_osdActive) drawOsd(p, area);
}

void VideoWidget::drawOsd(QPainter& p, const QRectF& area) {
    const qint64 el = m_osdClock.elapsed();
    if (el > 1000) return;
    const qreal a = el < 600 ? 1.0 : std::max(0.0, 1.0 - (el - 600) / 400.0);
    p.save();
    p.setOpacity(a);
    const QFont f = Theme::font(Theme::FontRole::BodyStrong);
    const QFontMetricsF fm(f);
    const qreal w = std::max<qreal>(104, fm.horizontalAdvance(m_osdText) + 32), h = m_osdText.isEmpty() ? 88 : 104;
    const QRectF r(area.center().x() - w / 2, area.center().y() - h / 2, w, h);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::scrim(0.59));
    p.drawRoundedRect(r, Theme::rLg + 6, Theme::rLg + 6);
    const int ip = 40;
    const qreal iy = m_osdText.isEmpty() ? r.center().y() - ip / 2.0 : r.top() + 18;
    if (!m_osdIcon.isEmpty())
        p.drawPixmap(QPointF(r.center().x() - ip / 2.0, iy),
                     Icons::pixmap(m_osdIcon, ip, kOnVideoFg, p.device() ? p.device()->devicePixelRatioF() : 1.0));
    if (!m_osdText.isEmpty()) {
        p.setFont(f);
        p.setPen(kOnVideoFg);
        p.drawText(QRectF(r.left(), r.bottom() - 34, r.width(), 22), Qt::AlignCenter, m_osdText);
    }
    p.restore();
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
    const Theme::Tokens& pt = Theme::plotTokens();
    // Chip fonts scale gently with the picture so overlays stay legible on big screens.
    const double scale = std::clamp(vr.height() / 720.0, 0.9, 1.6);
    QFont mono = Theme::font(Theme::FontRole::MonoNum);
    mono.setPointSizeF(mono.pointSizeF() * scale);
    mono.setWeight(QFont::DemiBold);
    QFont cap = Chip::defaultFont();
    cap.setPointSizeF(cap.pointSizeF() * scale);
    const double m = std::round(Theme::s3 * scale);

    if (m_safe) {
        // action safe 90 %, title safe 80 %
        p.setPen(QPen(Theme::onVideo(0.47), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        for (double k : {0.9, 0.8}) {
            const double w = vr.width() * k, h = vr.height() * k;
            p.drawRect(QRectF(vr.center().x() - w / 2, vr.center().y() - h / 2, w, h));
        }
    }
    if (m_cross) {
        p.setPen(QPen(Theme::onVideo(0.67), 1));
        const QPointF c = vr.center();
        p.drawLine(QPointF(c.x() - 14, c.y()), QPointF(c.x() + 14, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - 14), QPointF(c.x(), c.y() + 14));
    }
    qreal leftY = vr.top() + m;
    if (m_showTc && m_frame->videoTcStamped >= 0) {
        // NDI: the timecode stamped on the video and on the audio, or a red "missing" pill per stream
        const auto pill = [&](const QString& label, int stamped, const std::string& tc) {
            const bool ok = stamped == 1 && !tc.empty();
            const QString text = ok ? label + QStringLiteral("  ") + QString::fromStdString(tc) : label + QStringLiteral("  ") + tr("TC MISSING");
            const QRectF r = Chip::paint(p, QPointF(vr.left() + m, leftY), text, ok ? Chip::Kind::Neutral : Chip::Kind::Err, {}, true,
                                         &mono, ok ? QStringLiteral("clock") : QStringLiteral("triangle-exclamation-point"));
            leftY = r.bottom() + Theme::s1 * scale;
        };
        pill(tr("V"), m_frame->videoTcStamped, m_frame->timecode);
        if (m_frame->audioTcStamped >= 0) pill(tr("A"), m_frame->audioTcStamped, m_frame->audioTimecode);
    } else if (m_showTc && !m_frame->timecode.empty()) {
        const QRectF r = Chip::paint(p, QPointF(vr.left() + m, leftY), QString::fromStdString(m_frame->timecode),
                                     Chip::Kind::Neutral, {}, true, &mono, QStringLiteral("clock"));
        leftY = r.bottom() + Theme::s1 * scale;
    }
    if (m_showFmt && !m_formatText.isEmpty()) {
        QFont f = cap;
        f.setWeight(QFont::Medium);
        Chip::paint(p, QPointF(vr.left() + m, leftY), m_formatText, Chip::Kind::Neutral, {}, true, &f);
    }
    if (m_showScte && m_scteActive) {
        const double el = m_scteClock.elapsed() / 1000.0;
        QString txt, glyph;
        Chip::Kind kind = Chip::Kind::Info;
        if (m_scteOut) {
            if (m_scteDur > 0) {
                const double rem = m_scteDur - el;
                if (rem <= 0) m_scteActive = false;
                else txt = QStringLiteral("SCTE-35 OUT  %1 left").arg(Format::time(rem, 1));
            } else {
                txt = QStringLiteral("SCTE-35 OUT  %1").arg(Format::time(el));
            }
            kind = Chip::Kind::Live;
            glyph = QStringLiteral("●");
        } else {
            if (el > 6) m_scteActive = false;
            txt = QStringLiteral("SCTE-35  %1").arg(m_scteText.isEmpty() ? tr("RETURN") : m_scteText);
            glyph = QStringLiteral("↩");
        }
        if (m_scteActive) {
            const QSizeF s = Chip::sizeFor(txt, glyph, cap);
            Chip::paint(p, QPointF(vr.right() - m - s.width(), vr.top() + m), txt, kind, glyph, true, &cap);
            if (m_scteOut && !m_scteText.isEmpty()) {
                QFont f = cap;
                f.setWeight(QFont::Normal);
                const QSizeF s2 = Chip::sizeFor(m_scteText, {}, f);
                Chip::paint(p, QPointF(vr.right() - m - s2.width(), vr.top() + m + s.height() + Theme::s1 * scale), m_scteText,
                            Chip::Kind::Neutral, {}, true, &f);
            }
        }
    }
    if (m_showCc && !m_frame->captionText.empty()) {
        QFont f = Theme::font(Theme::FontRole::Body);
        f.setPointSizeF(std::clamp(vr.height() / 26.0, 11.0, 30.0));
        f.setWeight(QFont::Medium);
        const QFontMetricsF fm(f);
        const QStringList lines = QString::fromStdString(m_frame->captionText).split('\n', Qt::SkipEmptyParts);
        double w = 0;
        for (const auto& l : lines) w = std::max(w, fm.horizontalAdvance(l));
        QRectF r(0, 0, w + 2 * Theme::s3, lines.size() * fm.lineSpacing() + 2 * Theme::s2);
        r.moveCenter(QPointF(vr.center().x(), vr.bottom() - vr.height() * 0.12 - r.height() / 2));
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::scrim(0.78));
        p.drawRoundedRect(r, Theme::rSm, Theme::rSm);
        p.setFont(f);
        p.setPen(pt.plotFg.lighter(110));
        p.drawText(r.adjusted(0, Theme::s2, 0, -Theme::s2), Qt::AlignHCenter | Qt::AlignTop, lines.join('\n'));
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
