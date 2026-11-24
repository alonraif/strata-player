#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QString>
#include <QWidget>
#include <memory>
#include "core/Frames.h"

class QPainter;
class VideoGlView;
class QTimer;

// Video display with aspect-correct letterboxing (uses VideoFrame::sar) and QPainter overlays.
// Hosts one child view: an OpenGL view (texture upload) when a GL context can be created, otherwise a
// plain raster view (QPainter + QImage). The raster view is used when LP_NO_GL=1, on the offscreen /
// minimal QPA platforms, or when GL context creation fails, so the app never depends on GL.
class VideoWidget : public QWidget {
    Q_OBJECT
public:
    explicit VideoWidget(QWidget* parent = nullptr);
    ~VideoWidget() override;

    void setFrame(std::shared_ptr<const lp::VideoFrame> f);
    void clear();
    void setFormatText(const QString& s) { m_formatText = s; refresh(); }
    // SCTE-35: out=true starts a break (durSec<=0: unknown duration); out=false = return/other (badge fades).
    void scte35Event(bool out, double durSec, const QString& text);
    void setMessage(const QString& m);
    // Brief centred on-screen display (play/pause, seek, volume): Lucide icon + short text, fades out.
    void showOsd(const QString& iconName, const QString& text);
    // Empty state (no frame, no message): a large drop target with "Open file" / "Open stream" and up to
    // five recent sources. Off by default (multiview tiles keep the plain message).
    void setEmptyStateEnabled(bool on);
    void setRecentSources(const QStringList& realUrls);   // shown redacted; most recent first

    void setShowTimecode(bool v) { m_showTc = v; refresh(); }
    void setShowCaptions(bool v) { m_showCc = v; refresh(); }
    void setShowFormat(bool v) { m_showFmt = v; refresh(); }
    void setShowScte(bool v) { m_showScte = v; refresh(); }
    void setSafeArea(bool v) { m_safe = v; refresh(); }
    void setCenterCross(bool v) { m_cross = v; refresh(); }
    void setSmooth(bool v) { m_smooth = v; refresh(); }
    bool showTimecode() const { return m_showTc; }
    bool showCaptions() const { return m_showCc; }
    bool showFormat() const { return m_showFmt; }
    bool showScte() const { return m_showScte; }
    bool safeArea() const { return m_safe; }
    bool centerCross() const { return m_cross; }
    bool usingGl() const;
    QImage currentImage() const;
    // Human readable current SCTE-35 state ("SCTE-35 OUT 30s, 12.4s left"), empty if no cue is active.
    QString scteStateText() const;

    // --- used by the child views
    // Force the QPainter view (no GL), e.g. over X11 forwarding. Call before the first VideoWidget exists.
    static void setRasterOnly(bool on);
    static bool glAvailable();                // probes once per process
    QRectF videoRect(const QSizeF& area) const; // letterboxed display rect (applies SAR)
    void paintBackgroundRaster(QPainter& p, const QRectF& area);
    void paintOverlays(QPainter& p, const QRectF& area);
    const std::shared_ptr<const lp::VideoFrame>& frame() const { return m_frame; }
    bool smooth() const { return m_smooth; }

signals:
    void doubleClicked();
    void fileDropped(const QString& url);
    void openFileRequested();
    void openStreamRequested();
    void recentSourceActivated(const QString& url);

protected:
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    void refresh();
    void drawOverlays(QPainter& p, const QRectF& vr);
    void drawOsd(QPainter& p, const QRectF& area);
    void updateEmptyState();

    QWidget* m_view = nullptr;
    VideoGlView* m_gl = nullptr;
    std::shared_ptr<const lp::VideoFrame> m_frame;
    QImage m_img;   // raster path cache
    bool m_imgDirty = false;
    QString m_formatText, m_message;
    bool m_showTc = true, m_showCc = true, m_showFmt = true, m_showScte = true, m_safe = false, m_cross = false, m_smooth = true;

    // SCTE-35 badge state
    bool m_scteActive = false, m_scteOut = false;
    double m_scteDur = 0;
    QString m_scteText;
    QElapsedTimer m_scteClock;

    // centre OSD
    QString m_osdIcon, m_osdText;
    QElapsedTimer m_osdClock;
    QTimer* m_osdTimer = nullptr;
    bool m_osdActive = false;

    // empty state
    class VideoEmptyState* m_empty = nullptr;
    bool m_emptyEnabled = false;
};
