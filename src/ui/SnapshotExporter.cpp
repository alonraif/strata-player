#include "SnapshotExporter.h"
#include "theme/Theme.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QPainter>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <cmath>
#include "theme/Theme.h"

namespace {
QString sanitize(QString s) {
    s.replace(QRegularExpression("[^A-Za-z0-9._-]+"), "_");
    s.remove(QRegularExpression("^[_.]+|[_]+$"));
    return s.left(60);
}

QString sourceBaseName(const QString& src) {
    if (src.isEmpty()) return "snapshot";
    QString base;
    if (src.contains("://") && !src.startsWith("file://")) {
        const QUrl u(src);
        base = u.host();
        if (u.port() > 0) base += "-" + QString::number(u.port());
        const QString leaf = QFileInfo(u.path()).completeBaseName();
        if (base.isEmpty()) base = u.scheme();
        if (!leaf.isEmpty()) base += "-" + leaf;
    } else {
        base = QFileInfo(src).completeBaseName();
    }
    base = sanitize(base);
    return base.isEmpty() ? QString("snapshot") : base;
}

QString ptsText(double pts) {
    if (std::isnan(pts)) return "n/a";
    return QString("%1 s").arg(pts, 0, 'f', 3);
}
} // namespace

QString SnapshotExporter::timecodeOrPts(const lp::VideoFrame& f) {
    if (!f.timecode.empty()) {
        QString tc = QString::fromStdString(f.timecode);
        tc.replace(':', '-').replace(';', '-');
        return "tc" + tc;
    }
    if (!std::isnan(f.pts)) return QString("pts%1s").arg(f.pts, 0, 'f', 3);
    return QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
}

QString SnapshotExporter::autoFileName(const lp::VideoFrame& f, const QString& source) {
    return sourceBaseName(source) + "_" + timecodeOrPts(f) + ".png";
}

QString SnapshotExporter::uniquePath(const QString& dir, const QString& fileName) {
    const QDir d(dir);
    QString path = d.filePath(fileName);
    if (!QFileInfo::exists(path)) return path;
    const QFileInfo fi(fileName);
    for (int i = 2; i < 10000; ++i) {
        path = d.filePath(QString("%1_%2.%3").arg(fi.completeBaseName()).arg(i).arg(fi.suffix()));
        if (!QFileInfo::exists(path)) return path;
    }
    return path;
}

QString SnapshotExporter::defaultDir() {
    QString d = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (d.isEmpty()) d = QDir::homePath();
    return d;
}

QImage SnapshotExporter::render(const lp::VideoFrame& f, const SnapshotInfo& info, bool burnIn) {
    if (f.width <= 0 || f.height <= 0 || f.rgba.size() < size_t(f.width) * f.height * 4) return {};
    QImage img(f.rgba.data(), f.width, f.height, f.width * 4, QImage::Format_RGBA8888);
    const double sar = (f.sar > 0.01 && f.sar < 100) ? f.sar : 1.0;
    const int outW = std::max(1, int(std::lround(f.width * sar)));
    if (outW != f.width) img = img.scaled(outW, f.height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    else img = img.copy();
    img = img.convertToFormat(QImage::Format_RGB32);
    if (!burnIn) return img;

    const QString capture = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
    const QString pict = f.pictType == '?' ? QString("?") : QString(QChar(f.pictType));
    QStringList lines;
    lines << QString("%1").arg(info.source.isEmpty() ? QString("(unknown source)") : info.source);
    lines << QString("TC %1    PTS %2    pict %3%4")
                 .arg(f.timecode.empty() ? QString("--:--:--:--") : QString::fromStdString(f.timecode),
                      ptsText(f.pts), pict, f.keyframe ? " (key)" : "");
    QString fmt = info.formatLine.isEmpty()
        ? QString("%1x%2 | %3").arg(f.width).arg(f.height).arg(QString::fromStdString(f.pixFmt))
        : info.formatLine;
    lines << fmt;
    QString last = QString("captured %1").arg(capture);
    if (!info.scteState.isEmpty()) last += "    " + info.scteState;
    lines << last;

    const int px = std::max(11, img.height() / 42);
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    QFont font = Theme::font(Theme::FontRole::Mono);
    font.setPixelSize(px);
    p.setFont(font);
    const QFontMetrics fm(font);
    const int pad = px / 2, lh = fm.height();
    const int stripH = std::min(img.height(), lh * int(lines.size()) + pad * 2);
    const QRect strip(0, img.height() - stripH, img.width(), stripH);
    p.fillRect(strip, Theme::scrim(0.73));
    const Theme::Tokens& pt = Theme::plotTokens();   // burnt into the image: always the dark "on video" set
    int y = strip.top() + pad + fm.ascent();
    for (int i = 0; i < lines.size(); ++i) {
        const bool scte = (i == lines.size() - 1) && !info.scteState.isEmpty();
        p.setPen(i == 0 ? pt.accentFg : Theme::onVideo());
        const QString t = fm.elidedText(lines[i], Qt::ElideMiddle, img.width() - pad * 2);
        p.drawText(pad, y, t);
        if (scte) { // highlight the SCTE-35 part in red
            p.setPen(pt.err);
            const int off = fm.horizontalAdvance(QString("captured %1    ").arg(capture));
            p.drawText(pad + off, y, fm.elidedText(info.scteState, Qt::ElideRight, std::max(10, img.width() - pad * 2 - off)));
        }
        y += lh;
    }
    return img;
}
