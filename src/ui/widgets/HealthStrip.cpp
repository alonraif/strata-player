#include "HealthStrip.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <cmath>
#include "core/Player.h"
#include "theme/Format.h"
#include "theme/Theme.h"

namespace {
const QString kOk = QStringLiteral("✓"), kWarn = QStringLiteral("▲"), kErr = QStringLiteral("✕"),
              kDot = QStringLiteral("●"), kDash = QStringLiteral("–");
}

HealthStrip::HealthStrip(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("healthStrip"));
    setAccessibleName(tr("Signal health"));
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(Theme::s2, Theme::s1, Theme::s2, Theme::s1);
    lay->setSpacing(Theme::s1 + 2);
    for (int i = 0; i < 8; ++i) {
        auto* c = new Chip(this);
        m_chips[i] = c;
        const Item it = Item(i);
        if (it == Item::P1 || it == Item::P2 || it == Item::Loudness || it == Item::Signal) {
            c->setClickable(true);
            connect(c, &Chip::clicked, this, [this, it] { emit itemClicked(it); });
        }
        lay->addWidget(c);
        if (it == Item::Bitrate || it == Item::P2 || it == Item::Loudness) {
            auto* sep = new QWidget(this);   // 1 px divider between groups
            sep->setFixedSize(1, 14);
            sep->setObjectName(QStringLiteral("healthSep"));
            sep->setAttribute(Qt::WA_StyledBackground);
            lay->addWidget(sep);
            if (it == Item::P2) m_trSep = sep;
        }
    }
    lay->addStretch(1);
    m_msg = new QLabel(this);
    m_msg->setProperty("role", "caption");
    m_msg->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_msg);
    auto restyle = [this] {
        setStyleSheet(QStringLiteral("#healthSep { background: %1; }").arg(Theme::tok().stroke.name()));
    };
    restyle();
    connect(&Theme::instance(), &Theme::changed, this, restyle);
    reset();
}

Chip* HealthStrip::chip(Item i) const { return m_chips[int(i)]; }

QSize HealthStrip::sizeHint() const { return {QWidget::sizeHint().width(), 28}; }

void HealthStrip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Theme::tok().bg1);
    p.setPen(Theme::tok().stroke);
    p.drawLine(0, 0, width(), 0);
}

void HealthStrip::reset() {
    setSignal(tr("No source"), Chip::Kind::Neutral, QStringLiteral("○"), tr("Nothing is open"));
    auto dash = [this](Item i, const QString& label, const QString& tip) {
        Chip* c = chip(i);
        c->setText(label + QStringLiteral(" ") + kDash);
        c->setKind(Chip::Kind::Neutral);
        c->setGlyph({});
        c->setToolTip(tip);
    };
    dash(Item::Bitrate, tr("Bitrate"), tr("Input bit rate (last second)"));
    dash(Item::Loudness, tr("I"), tr("Integrated loudness (EBU R128)"));
    dash(Item::AvSync, tr("A/V"), tr("Audio/video offset at presentation"));
    dash(Item::Dropped, tr("Dropped"), tr("Video frames dropped by the renderer"));
    dash(Item::Hw, tr("HW"), tr("Hardware decoding"));
    chip(Item::P1)->hide();
    chip(Item::P2)->hide();
    if (m_trSep) m_trSep->hide();
    setMessage({});
}

void HealthStrip::setSignal(const QString& text, Chip::Kind kind, const QString& glyph, const QString& toolTip) {
    Chip* c = chip(Item::Signal);
    c->setText(text);
    c->setKind(kind);
    c->setGlyph(glyph);
    c->setToolTip(toolTip.isEmpty() ? text : toolTip);
}

void HealthStrip::setStats(const lp::PlayerStats& s) {
    Chip* b = chip(Item::Bitrate);
    b->setText(Format::bitrate(s.inputBitrateBps));
    b->setGlyph({});
    b->setIconName(QStringLiteral("activity"));
    b->setToolTip(tr("Input bit rate (last second): %1\nRead so far: %2").arg(Format::bitrate(s.inputBitrateBps), Format::bytes(qint64(s.bytesRead))));

    Chip* av = chip(Item::AvSync);
    double ms = std::round(s.avSyncMs);
    if (ms == 0) ms = 0;   // no "-0 ms"
    const double a = std::abs(ms);
    av->setText(tr("A/V %1 ms").arg(ms, 0, 'f', 0));
    if (s.videoFramesPresented == 0 || std::isnan(ms)) { av->setKind(Chip::Kind::Neutral); av->setGlyph({}); av->setText(tr("A/V ") + kDash); }
    else if (a <= 45) { av->setKind(Chip::Kind::Neutral); av->setGlyph(kOk); }
    else if (a <= 125) { av->setKind(Chip::Kind::Warn); av->setGlyph(kWarn); }
    else { av->setKind(Chip::Kind::Err); av->setGlyph(kErr); }
    av->setToolTip(tr("Video pts minus master clock at presentation: %1 ms\n(within ±45 ms is fine, beyond ±125 ms is noticeable)").arg(ms, 0, 'f', 1));

    Chip* d = chip(Item::Dropped);
    d->setText(tr("Dropped %1").arg(s.videoFramesDropped));
    const double ratio = s.videoFramesPresented ? double(s.videoFramesDropped) / double(s.videoFramesPresented + s.videoFramesDropped) : 0;
    if (s.videoFramesDropped == 0) { d->setKind(Chip::Kind::Neutral); d->setGlyph(kOk); }
    else if (ratio < 0.01) { d->setKind(Chip::Kind::Warn); d->setGlyph(kWarn); }
    else { d->setKind(Chip::Kind::Err); d->setGlyph(kErr); }
    d->setToolTip(tr("Frames presented %1, dropped %2, decoded %3, decode errors %4")
                      .arg(s.videoFramesPresented).arg(s.videoFramesDropped).arg(s.videoFramesDecoded).arg(s.decodeErrors));

    Chip* h = chip(Item::Hw);
    const bool hw = !s.hwaccel.empty() && s.hwaccel != "none";
    h->setText(hw ? QString::fromStdString(s.hwaccel) : tr("Software"));
    h->setIconName(QStringLiteral("cpu"));
    h->setKind(hw ? Chip::Kind::Accent : Chip::Kind::Neutral);
    h->setToolTip(hw ? tr("Hardware decoding: %1").arg(QString::fromStdString(s.hwaccel)) : tr("Software decoding"));
}

void HealthStrip::setTr101290(quint64 p1, quint64 p2, bool isTs, const QString& p1Detail, const QString& p2Detail) {
    Chip* c1 = chip(Item::P1);
    Chip* c2 = chip(Item::P2);
    c1->setVisible(isTs);
    c2->setVisible(isTs);
    if (m_trSep) m_trSep->setVisible(isTs);
    if (!isTs) return;
    auto set = [](Chip* c, const QString& name, quint64 n, Chip::Kind bad, const QString& badGlyph, const QString& detail) {
        if (n == 0) { c->setText(name); c->setGlyph(kOk); c->setKind(Chip::Kind::Ok); }
        else { c->setText(QStringLiteral("%1  %2").arg(name).arg(n)); c->setGlyph(badGlyph); c->setKind(bad); }
        QString tip = HealthStrip::tr("TR 101 290 %1: %2").arg(name, n == 0 ? HealthStrip::tr("no errors") : HealthStrip::tr("%1 errors").arg(n));
        if (!detail.isEmpty()) tip += QStringLiteral("\n") + detail;
        tip += HealthStrip::tr("\nClick to open the TS workspace");
        c->setToolTip(tip);
    };
    set(c1, tr("P1"), p1, Chip::Kind::Err, kErr, p1Detail);
    set(c2, tr("P2"), p2, Chip::Kind::Warn, kWarn, p2Detail);
}

void HealthStrip::setLoudness(double lufs, double target) {
    Chip* c = chip(Item::Loudness);
    if (std::isnan(lufs) || lufs <= -69.0) {
        c->setText(tr("I ") + kDash);
        c->setKind(Chip::Kind::Neutral);
        c->setGlyph({});
        c->setToolTip(tr("Integrated loudness (EBU R128): no gated signal yet\nClick to open the Audio workspace"));
        return;
    }
    const double dev = lufs - target;
    const double a = std::abs(dev);
    c->setText(tr("I %1 LUFS").arg(lufs, 0, 'f', 1));
    if (a <= 1.0) { c->setKind(Chip::Kind::Ok); c->setGlyph(kOk); }
    else if (a <= 3.0) { c->setKind(Chip::Kind::Warn); c->setGlyph(kWarn); }
    else { c->setKind(Chip::Kind::Err); c->setGlyph(kErr); }
    c->setToolTip(tr("Integrated loudness %1 LUFS (%2%3 LU vs target %4 LUFS)\nClick to open the Audio workspace")
                      .arg(lufs, 0, 'f', 1).arg(dev >= 0 ? QStringLiteral("+") : QString()).arg(dev, 0, 'f', 1).arg(target, 0, 'f', 0));
}

void HealthStrip::setMessage(const QString& text) {
    m_msg->setText(text);
    m_msg->setToolTip(text);
}
