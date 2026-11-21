#include "Theme.h"
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFontDatabase>
#include <QHash>
#include <QMenu>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QWidget>
#include <algorithm>
#include <cmath>

namespace {

QColor hex(const char* s) { return QColor(QString::fromLatin1(s)); }

Theme::Tokens darkTokens() {
    Theme::Tokens t;
    t.dark = true;
    t.bg0 = hex("#0b0c0e"); t.bg1 = hex("#141518"); t.bg2 = hex("#1b1d21"); t.bg3 = hex("#24272c"); t.bg4 = hex("#2e3238");
    t.stroke = hex("#2a2d33"); t.strokeStrong = hex("#3a3e46");
    t.fg = hex("#e6e8eb"); t.fgMuted = hex("#a3a9b3"); t.fgDim = hex("#717883");
    t.accent = hex("#2b6fe0"); t.accentFg = hex("#5c9dff"); t.onAccent = hex("#ffffff");
    t.ok = hex("#2fbf8f"); t.warn = hex("#f0b429"); t.err = hex("#ff6b4a"); t.info = hex("#56b4e9");
    t.tallyPgm = hex("#e5484d"); t.tallyPvw = hex("#2fbf8f"); t.scte = hex("#ff7a5c");
    t.live = hex("#d92d32"); t.rec = hex("#d92d32");
    t.loudOk = hex("#3fc16c"); t.loudWarn = hex("#f0b429"); t.loudOver = hex("#e5484d");
    t.plotBg = hex("#0d1014"); t.plotGrid = QColor(255, 255, 255, 26); t.plotGridStrong = QColor(255, 255, 255, 50);
    t.plotFg = hex("#d7dae0"); t.plotFgDim = hex("#8b939e");
    t.seriesVideo = hex("#4c8df6"); t.seriesAudio = hex("#2fbf8f"); t.seriesOther = hex("#a77bf0");
    t.gopI = hex("#ff6b4a"); t.gopP = hex("#4c8df6"); t.gopB = hex("#2fbf8f");
    t.chR = hex("#eb3c3c"); t.chG = hex("#3cdc5a"); t.chB = hex("#466efa"); t.luma = hex("#d7dae0");
    t.cyan = hex("#2dc4d6"); t.purple = hex("#a77bf0"); t.teal = hex("#4fd1b0"); t.pink = hex("#f06eb4"); t.gray = hex("#8b939e");
    t.evInfo = t.gray; t.evWarning = t.warn; t.evError = t.err; t.evScte35 = t.scte; t.evTimecode = t.cyan;
    t.evCaption = hex("#3fc16c"); t.evHdr = t.purple; t.evAfd = t.teal; t.evTsError = hex("#ff5d6c");
    t.evStreamChange = hex("#4c8df6"); t.evRecording = t.pink;
    return t;
}

Theme::Tokens lightTokens() {
    Theme::Tokens t = darkTokens();  // plot / series colours sit on the dark plot well: shared
    t.dark = false;
    t.bg0 = hex("#0b0c0e");  // video well stays near-black
    t.bg1 = hex("#f3f4f6"); t.bg2 = hex("#ffffff"); t.bg3 = hex("#eaecef"); t.bg4 = hex("#dde1e6");
    t.stroke = hex("#dcdfe4"); t.strokeStrong = hex("#c3c8cf");
    t.fg = hex("#17191c"); t.fgMuted = hex("#535a64"); t.fgDim = hex("#7b828c");
    t.accent = hex("#2563eb"); t.accentFg = hex("#1d5bd8"); t.onAccent = hex("#ffffff");
    t.ok = hex("#00805c"); t.warn = hex("#a86400"); t.err = hex("#c4401a"); t.info = hex("#0072b2");
    t.tallyPgm = hex("#d92d32"); t.tallyPvw = hex("#00805c"); t.scte = hex("#d1501f");
    t.live = hex("#d92d32"); t.rec = hex("#d92d32");
    t.loudOk = hex("#00805c"); t.loudWarn = hex("#a86400"); t.loudOver = hex("#c4401a");
    t.cyan = hex("#0e7c8a"); t.purple = hex("#7c4dcc"); t.teal = hex("#0f8a72"); t.pink = hex("#c2408a"); t.gray = hex("#6b7280");
    t.evInfo = t.gray; t.evWarning = t.warn; t.evError = t.err; t.evScte35 = t.scte; t.evTimecode = t.cyan;
    t.evCaption = t.ok; t.evHdr = t.purple; t.evAfd = t.teal; t.evTsError = hex("#d0303f");
    t.evStreamChange = t.accentFg; t.evRecording = t.pink;
    return t;
}

double lin(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double luminance(const QColor& c) { return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF()); }

// Font sizes are specified in device-independent px; macOS maps 1 pt = 1 px, Windows/Linux 1 pt = 4/3 px.
double pxToPt(double px) {
#ifdef Q_OS_MACOS
    return px;
#else
    return px * 0.75;
#endif
}
constexpr double kBodyPx =
#ifdef Q_OS_MACOS
    13;
#else
    12;
#endif

QString gUiFamily, gMonoFamily;

QString rgba(const QColor& c) {
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(QString::number(c.alphaF(), 'f', 3));
}
QString withAlpha(const QColor& c, double a) { QColor x = c; x.setAlphaF(float(a)); return rgba(x); }

// Rounded (translucent) menus need a compositor. X11 may run without one (translucent windows then render
// black), and probing _NET_WM_CM_S0 would need xcb headers, so on xcb menus stay opaque and square.
bool translucentMenus() { return QGuiApplication::platformName() != QLatin1String("xcb"); }

// Translucent-background QMenus so the QSS border-radius shows real rounded corners.
class MenuPolisher : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::Polish)
            if (auto* m = qobject_cast<QMenu*>(o))
                if (!m->testAttribute(Qt::WA_TranslucentBackground)) {
                    m->setAttribute(Qt::WA_TranslucentBackground);
                    m->setWindowFlag(Qt::FramelessWindowHint);
                    m->setWindowFlag(Qt::NoDropShadowWindowHint, false);
                }
        return false;
    }
};

} // namespace

// ------------------------------------------------------------------------------------------------

Theme& Theme::instance() {
    static Theme* t = new Theme;  // intentionally leaked: lives as long as the process (no static-teardown order issues)
    return *t;
}

Theme::Theme() {
    m_mode = Mode::Dark;
    m_tokens = darkTokens();
}

Theme::~Theme() { delete m_tmp; }

bool Theme::systemModeSupported() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return true;
#else
    return false;
#endif
}

Theme::Tokens Theme::tokensFor(Mode m) {
    if (m == Mode::System) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        if (qGuiApp && qGuiApp->styleHints()->colorScheme() == Qt::ColorScheme::Light) return lightTokens();
#endif
        return darkTokens();
    }
    return m == Mode::Light ? lightTokens() : darkTokens();
}

const Theme::Tokens& Theme::plotTokens() {
    static const Tokens t = darkTokens();
    return t;
}

double Theme::contrastRatio(const QColor& a, const QColor& b) {
    double la = luminance(a), lb = luminance(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

QColor Theme::mix(const QColor& bg, const QColor& fg, double alpha) {
    alpha = std::clamp(alpha, 0.0, 1.0);
    return QColor::fromRgbF(float(bg.redF() * (1 - alpha) + fg.redF() * alpha), float(bg.greenF() * (1 - alpha) + fg.greenF() * alpha),
                            float(bg.blueF() * (1 - alpha) + fg.blueF() * alpha), 1.0f);
}

Theme::Mode Theme::modeFromString(const QString& s, Mode fallback) {
    const QString l = s.trimmed().toLower();
    if (l == QLatin1String("dark")) return Mode::Dark;
    if (l == QLatin1String("light")) return Mode::Light;
    if (l == QLatin1String("system") || l == QLatin1String("auto")) return Mode::System;
    return fallback;
}

QString Theme::modeToString(Mode m) {
    switch (m) {
    case Mode::Dark: return QStringLiteral("dark");
    case Mode::Light: return QStringLiteral("light");
    case Mode::System: return QStringLiteral("system");
    }
    return QStringLiteral("dark");
}

Theme::Mode Theme::savedMode() { return modeFromString(QSettings().value("ui/theme", "dark").toString()); }

void Theme::setMode(Mode m, bool persist) {
    if (persist) QSettings().setValue("ui/theme", modeToString(m));
    m_mode = m;
    apply();
}

void Theme::resolve() {
    Mode eff = m_mode;
    if (eff == Mode::System && !systemModeSupported()) eff = Mode::Dark;
    m_tokens = tokensFor(eff);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (!m_systemHooked && qGuiApp) {
        m_systemHooked = true;
        connect(qGuiApp->styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (m_mode == Mode::System) apply();
        });
    }
#endif
}

// ---- fonts -----------------------------------------------------------------------------------------

void Theme::registerFonts() {
    static bool done = false;
    if (done) return;
    done = true;
    const QStringList files = QDir(QStringLiteral(":/fonts")).entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files);
    for (const QString& f : files) {
        const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/") + f);
        if (id < 0) { qWarning("Theme: failed to register font %s", qPrintable(f)); continue; }
        for (const QString& fam : QFontDatabase::applicationFontFamilies(id)) {
            if (fam.startsWith(QLatin1String("Inter")) && gUiFamily.isEmpty()) gUiFamily = fam;
            if (fam.startsWith(QLatin1String("JetBrains Mono")) && gMonoFamily.isEmpty()) gMonoFamily = fam;
        }
    }
}

QString Theme::uiFamily() {
    if (!gUiFamily.isEmpty()) return gUiFamily;
    return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
}

QString Theme::monoFamily() {
    if (!gMonoFamily.isEmpty()) return gMonoFamily;
    return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
}

QFont Theme::font(FontRole role, double delta) {
    QFont f;
    double px = kBodyPx;
    bool mono = false, tabular = false;
    QFont::Weight w = QFont::Normal;
    switch (role) {
    case FontRole::Caption: px = 11; break;
    case FontRole::Body: break;
    case FontRole::BodyStrong: w = QFont::DemiBold; break;
    case FontRole::Title: px = 15; w = QFont::DemiBold; break;
    case FontRole::Display: px = 20; w = QFont::DemiBold; break;
    case FontRole::Mono: px = kBodyPx - 1; mono = true; break;
    case FontRole::MonoNum:
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        tabular = true;
#else
        px = kBodyPx - 1; mono = true;
#endif
        break;
    }
    if (mono) {
        f.setFamily(monoFamily());
        f.setStyleHint(QFont::Monospace);
        f.setFixedPitch(true);
    } else {
        f.setFamily(uiFamily());
        f.setStyleHint(QFont::SansSerif);
    }
    f.setWeight(w);
    f.setPointSizeF(std::max(6.0, pxToPt(px) + delta));
    f.setHintingPreference(QFont::PreferNoHinting);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    if (tabular) f.setFeature("tnum", 1);
#else
    (void)tabular;
#endif
    return f;
}

// ---- status / event helpers ---------------------------------------------------------------------------

QColor Theme::statusColor(Status s) const {
    switch (s) {
    case Status::Ok: return m_tokens.ok;
    case Status::Warn: return m_tokens.warn;
    case Status::Err: return m_tokens.err;
    case Status::Info: return m_tokens.info;
    case Status::Neutral: return m_tokens.fgDim;
    }
    return m_tokens.fgDim;
}

QString Theme::statusGlyph(Status s) {
    switch (s) {
    case Status::Ok: return QStringLiteral("✓");     // ✓
    case Status::Warn: return QStringLiteral("▲");   // ▲
    case Status::Err: return QStringLiteral("✕");    // ✕
    case Status::Info: return QStringLiteral("i");
    case Status::Neutral: return QStringLiteral("●"); // ●
    }
    return QStringLiteral("●");
}

QString Theme::statusIcon(Status s) {
    switch (s) {
    case Status::Ok: return QStringLiteral("circle-check");
    case Status::Warn: return QStringLiteral("triangle-exclamation-point");
    case Status::Err: return QStringLiteral("circle-x");
    case Status::Info: return QStringLiteral("info");
    case Status::Neutral: return QStringLiteral("circle");
    }
    return QStringLiteral("circle");
}

QColor Theme::typeColor(lp::EventType t, bool onPlot) const {
    const Tokens& k = onPlot ? plotTokens() : m_tokens;
    using T = lp::EventType;
    switch (t) {
    case T::Info: return k.evInfo;
    case T::Warning: return k.evWarning;
    case T::Error: return k.evError;
    case T::Scte35: return k.evScte35;
    case T::Timecode: return k.evTimecode;
    case T::Caption: return k.evCaption;
    case T::Hdr: return k.evHdr;
    case T::Afd: return k.evAfd;
    case T::TsError: return k.evTsError;
    case T::StreamChange: return k.evStreamChange;
    case T::Recording: return k.evRecording;
    }
    return k.evInfo;
}

void Theme::repolish(QWidget* w) {
    if (!w) return;
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

// ---- palette + QSS ------------------------------------------------------------------------------------

QColor Theme::onVideo(double alpha) { QColor c = hex("#e9ebee"); c.setAlphaF(float(std::clamp(alpha, 0.0, 1.0))); return c; }
QColor Theme::scrim(double alpha) { QColor c(Qt::black); c.setAlphaF(float(std::clamp(alpha, 0.0, 1.0))); return c; }
QString Theme::css(const QColor& c) { return c.alpha() == 255 ? c.name() : rgba(c); }

QString Theme::iconFile(const QString& name, const QColor& c, int px) {
    if (!m_tmp) {
        m_tmp = new QTemporaryDir(QDir::tempPath() + QStringLiteral("/strata-player-theme-XXXXXX"));
        // The singleton is never destroyed, so remove the tinted-icon dir explicitly when the app quits.
        if (qApp) connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { delete m_tmp; m_tmp = nullptr; }, Qt::SingleShotConnection);
    }
    if (!m_tmp->isValid()) return {};
    const QString out = m_tmp->path() + QStringLiteral("/%1-%2-%3.svg").arg(name, c.name().mid(1)).arg(px);
    if (QFile::exists(out)) return out;
    QFile in(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!in.open(QIODevice::ReadOnly)) return {};
    QByteArray svg = in.readAll();
    svg.replace("currentColor", c.name().toLatin1());
    svg.replace("width=\"24\"", QByteArray("width=\"") + QByteArray::number(px) + "\"");
    svg.replace("height=\"24\"", QByteArray("height=\"") + QByteArray::number(px) + "\"");
    if (px <= 14) svg.replace("stroke-width=\"2\"", "stroke-width=\"2.5\"");
    QFile o(out);
    if (!o.open(QIODevice::WriteOnly)) return {};
    o.write(svg);
    return out;
}

QString Theme::styleSheet() const {
    const Tokens& t = m_tokens;
    auto* self = const_cast<Theme*>(this);
    const QColor field = t.dark ? t.bg1 : t.bg2;
    const QColor altRow = mix(t.bg2, t.fg, t.dark ? 0.025 : 0.03);
    const QColor accentTint = mix(t.bg2, t.accent, t.dark ? 0.28 : 0.16);
    const QColor accentTintHover = mix(t.bg2, t.accent, t.dark ? 0.36 : 0.22);
    const QColor accentHover = t.dark ? t.accent.lighter(112) : t.accent.darker(110);
    const QColor handle = t.dark ? hex("#e6e8eb") : hex("#ffffff");
    const QColor menuBg = t.dark ? t.bg3 : t.bg2;
    const QColor menuSel = t.dark ? t.bg4 : t.bg3;
    auto tinted = [&](const QColor& c) { return mix(t.bg2, c, t.dark ? 0.20 : 0.12); };

    QHash<QString, QString> v;
    auto put = [&](const char* k, const QColor& c) { v.insert(QString::fromLatin1(k), c.alpha() == 255 ? c.name() : rgba(c)); };
    put("bg0", t.bg0); put("bg1", t.bg1); put("bg2", t.bg2); put("bg3", t.bg3); put("bg4", t.bg4);
    put("stroke", t.stroke); put("strokeStrong", t.strokeStrong);
    put("fg", t.fg); put("fgMuted", t.fgMuted); put("fgDim", t.fgDim);
    put("accent", t.accent); put("accentFg", t.accentFg); put("onAccent", t.onAccent);
    put("accentTint", accentTint); put("accentTintHover", accentTintHover); put("accentHover", accentHover);
    put("field", field); put("altRow", altRow); put("handle", handle); put("menuBg", menuBg); put("menuSel", menuSel);
    put("ok", t.ok); put("warn", t.warn); put("err", t.err); put("info", t.info); put("live", t.live); put("rec", t.rec);
    put("okTint", tinted(t.ok)); put("warnTint", tinted(t.warn)); put("errTint", tinted(t.err)); put("infoTint", tinted(t.info));
    put("accentChip", tinted(t.accent));
    v.insert("scroll", withAlpha(t.fg, t.dark ? 0.22 : 0.28));
    v.insert("scrollHover", withAlpha(t.fg, t.dark ? 0.38 : 0.45));
    v.insert("okLine", withAlpha(t.ok, 0.45)); v.insert("warnLine", withAlpha(t.warn, 0.45));
    v.insert("errLine", withAlpha(t.err, 0.45)); v.insert("infoLine", withAlpha(t.info, 0.45));
    v.insert("accentLine", withAlpha(t.accentFg, 0.45));
    // sizes
    auto pt = [](double px) { return QString::number(pxToPt(px), 'f', 2) + QStringLiteral("pt"); };
    v.insert("fsCaption", pt(11)); v.insert("fsTitle", pt(15)); v.insert("fsDisplay", pt(20)); v.insert("fsMono", pt(kBodyPx - 1));
    v.insert("monoFamily", monoFamily());
    v.insert("rSm", QString::number(rSm)); v.insert("rMd", QString::number(rMd)); v.insert("rLg", QString::number(rLg));
    v.insert("rMenu", QString::number(translucentMenus() ? rLg : 0));
    // icons for sub-controls (QSS cannot tint, so tinted copies are written to a temp dir)
    auto url = [&](const char* key, const QString& name, const QColor& c, int px) {
        const QString f = self->iconFile(name, c, px);
        // Quoted + escaped: temp paths may contain spaces, quotes or parentheses (Windows user profiles).
        QString esc = QDir::fromNativeSeparators(f);
        esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
        v.insert(QString::fromLatin1(key), f.isEmpty() ? QStringLiteral("none") : QStringLiteral("url(\"%1\")").arg(esc));
    };
    url("icChevDown", "chevron-down", t.fgMuted, 12);
    url("icChevDownDis", "chevron-down", t.fgDim, 12);
    url("icChevUp", "chevron-up", t.fgMuted, 12);
    url("icChevUpDis", "chevron-up", t.fgDim, 12);
    url("icCheckOn", "check", t.onAccent, 12);
    url("icMinusOn", "minus", t.onAccent, 12);
    url("icCheckMenu", "check", t.fg, 14);
    url("icClose", "x", t.fgMuted, 12);
    url("icFloat", "copy", t.fgMuted, 12);

    QString qss = QStringLiteral(R"QSS(
QMainWindow, QDialog { background: {{bg1}}; }
QMainWindow::separator { background: {{bg1}}; width: 4px; height: 4px; }
QMainWindow::separator:hover { background: {{accent}}; }
QToolTip { background: {{bg3}}; color: {{fg}}; border: 1px solid {{strokeStrong}}; border-radius: {{rSm}}px; padding: 4px 8px; }

/* ---- toolbars & tool buttons ---- */
QToolBar { background: {{bg1}}; border: none; border-bottom: 1px solid {{stroke}}; spacing: 4px; padding: 4px 8px; }
QToolBar::separator { background: {{stroke}}; width: 1px; height: 1px; margin: 6px 4px; }
QToolBar QLabel { padding: 0 4px; }
QToolButton { background: transparent; color: {{fg}}; border: 1px solid transparent; border-radius: {{rMd}}px; padding: 4px; min-width: 18px; min-height: 18px; }
QToolButton:hover { background: {{bg3}}; }
QToolButton:pressed { background: {{bg4}}; }
QToolButton:checked { background: {{accentTint}}; color: {{accentFg}}; }
QToolButton:checked:hover { background: {{accentTintHover}}; }
QToolButton:disabled { color: {{fgDim}}; background: transparent; }
QToolButton:focus { border-color: {{accent}}; }
QToolButton[popupMode="1"] { padding-right: 16px; }
QToolButton::menu-button { border: none; width: 14px; }
QToolButton::menu-arrow, QToolButton::menu-indicator { image: {{icChevDown}}; width: 10px; height: 10px; subcontrol-origin: padding; subcontrol-position: right center; }
/* Icon-only buttons that open a menu read as a single glyph: no indicator (opt back in with chevron="true"). */
IconButton::menu-indicator { image: none; width: 0; height: 0; }
IconButton[chevron="true"]::menu-indicator { image: {{icChevDown}}; width: 10px; height: 10px; }
IconButton[chevron="true"] { padding-right: 12px; }

/* ---- push buttons ---- */
QPushButton { background: {{bg3}}; color: {{fg}}; border: 1px solid {{strokeStrong}}; border-radius: {{rMd}}px; padding: 4px 12px; min-height: 18px; }
QPushButton:hover { background: {{bg4}}; }
QPushButton:pressed { background: {{bg4}}; border-color: {{fgDim}}; }
QPushButton:checked { background: {{accentTint}}; color: {{accentFg}}; border-color: {{accentLine}}; }
QPushButton:focus { border-color: {{accent}}; }
QPushButton:disabled { background: {{bg2}}; color: {{fgDim}}; border-color: {{stroke}}; }
QPushButton[variant="primary"] { background: {{accent}}; color: {{onAccent}}; border-color: {{accent}}; font-weight: 600; }
QPushButton[variant="primary"]:hover { background: {{accentHover}}; border-color: {{accentHover}}; }
QPushButton[variant="primary"]:focus { border-color: {{fg}}; }
QPushButton[variant="primary"]:disabled { background: {{bg3}}; color: {{fgDim}}; border-color: {{stroke}}; }
QPushButton[variant="flat"] { background: transparent; border-color: transparent; }
QPushButton[variant="flat"]:hover { background: {{bg3}}; }
QPushButton::menu-indicator { image: {{icChevDown}}; width: 10px; height: 10px; subcontrol-origin: padding; subcontrol-position: right center; right: 6px; }

/* ---- fields ---- */
QLineEdit, QComboBox, QAbstractSpinBox, QPlainTextEdit, QTextEdit {
  background: {{field}}; color: {{fg}}; border: 1px solid {{strokeStrong}}; border-radius: {{rMd}}px;
  selection-background-color: {{accent}}; selection-color: {{onAccent}}; }
QLineEdit, QComboBox, QAbstractSpinBox { padding: 3px 8px; min-height: 18px; }
QPlainTextEdit, QTextEdit { padding: 2px; }
QLineEdit:hover, QComboBox:hover, QAbstractSpinBox:hover { border-color: {{fgDim}}; }
QLineEdit:focus, QComboBox:focus, QAbstractSpinBox:focus { border: 2px solid {{accent}}; padding: 2px 7px; }
QPlainTextEdit:focus, QTextEdit:focus { border: 2px solid {{accent}}; padding: 1px; }
QLineEdit:disabled, QComboBox:disabled, QAbstractSpinBox:disabled, QPlainTextEdit:disabled, QTextEdit:disabled { background: {{bg2}}; color: {{fgDim}}; border-color: {{stroke}}; }
QLineEdit[readOnly="true"] { background: {{bg2}}; }
QComboBox { padding-right: 24px; }
QComboBox:focus { padding-right: 23px; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 22px; border: none; background: transparent; }
QComboBox::down-arrow { image: {{icChevDown}}; width: 12px; height: 12px; }
QComboBox::down-arrow:disabled { image: {{icChevDownDis}}; }
QComboBox QAbstractItemView { background: {{menuBg}}; color: {{fg}}; border: 1px solid {{strokeStrong}}; padding: 4px; outline: 0;
  selection-background-color: {{menuSel}}; selection-color: {{fg}}; }
QAbstractSpinBox { padding-right: 20px; }
QAbstractSpinBox:focus { padding-right: 19px; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { subcontrol-origin: border; width: 18px; border: none; background: transparent; }
QAbstractSpinBox::up-button { subcontrol-position: top right; margin: 2px 2px 0 0; border-top-right-radius: {{rSm}}px; }
QAbstractSpinBox::down-button { subcontrol-position: bottom right; margin: 0 2px 2px 0; border-bottom-right-radius: {{rSm}}px; }
QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover { background: {{bg3}}; }
QAbstractSpinBox::up-arrow { image: {{icChevUp}}; width: 10px; height: 10px; }
QAbstractSpinBox::down-arrow { image: {{icChevDown}}; width: 10px; height: 10px; }
QAbstractSpinBox::up-arrow:disabled, QAbstractSpinBox::up-arrow:off { image: {{icChevUpDis}}; }
QAbstractSpinBox::down-arrow:disabled, QAbstractSpinBox::down-arrow:off { image: {{icChevDownDis}}; }

/* ---- tabs ---- */
QTabWidget::pane { border: 0; }
QTabBar { qproperty-drawBase: 0; }
QTabBar::tab { background: transparent; color: {{fgMuted}}; border: none; border-bottom: 2px solid transparent; padding: 6px 12px; margin: 0 2px; }
QTabBar::tab:hover { color: {{fg}}; }
QTabBar::tab:selected { color: {{fg}}; border-bottom-color: {{accent}}; }
QTabBar::tab:disabled { color: {{fgDim}}; }
QTabBar::close-button { image: {{icClose}}; subcontrol-position: right; }
QTabBar::close-button:hover { background: {{bg3}}; border-radius: {{rSm}}px; }

/* ---- docks ---- */
QDockWidget { color: {{fg}}; font-weight: 600; titlebar-close-icon: {{icClose}}; titlebar-normal-icon: {{icFloat}}; }
QDockWidget::title { background: {{bg2}}; color: {{fg}}; padding: 6px 8px; border-bottom: 1px solid {{stroke}}; text-align: left; }
QDockWidget::close-button, QDockWidget::float-button { border: none; background: transparent; padding: 2px; border-radius: {{rSm}}px; }
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: {{bg3}}; }

/* ---- item views ---- */
QHeaderView { background: {{bg2}}; border: none; }
QHeaderView::section { background: {{bg2}}; color: {{fgMuted}}; border: none; border-bottom: 1px solid {{stroke}}; padding: 4px 8px; }
QHeaderView::section:horizontal { border-right: 1px solid {{stroke}}; }
QHeaderView::section:hover { color: {{fg}}; }
QHeaderView::up-arrow { image: {{icChevUp}}; width: 10px; height: 10px; subcontrol-position: center right; padding-right: 4px; }
QHeaderView::down-arrow { image: {{icChevDown}}; width: 10px; height: 10px; subcontrol-position: center right; padding-right: 4px; }
QTableCornerButton::section { background: {{bg2}}; border: none; border-bottom: 1px solid {{stroke}}; }
QTreeView, QTableView, QListView, QTreeWidget, QTableWidget, QListWidget {
  background: {{bg2}}; alternate-background-color: {{altRow}}; color: {{fg}}; border: none; outline: 0;
  gridline-color: {{stroke}}; selection-background-color: {{accentTint}}; selection-color: {{fg}}; }
QTreeView::item, QListView::item { padding: 2px 4px; }
QTreeView::item:hover, QListView::item:hover, QTableView::item:hover { background: {{bg3}}; }
QTreeView::item:selected, QListView::item:selected, QTableView::item:selected { background: {{accentTint}}; color: {{fg}}; }
QTreeView::item:selected:!active, QListView::item:selected:!active, QTableView::item:selected:!active { background: {{bg4}}; }
/* keyboard focus inside a view: the current row/cell carries a 1 px accent ring */
QTreeView::item:focus, QListView::item:focus, QTableView::item:focus { border: 1px solid {{accent}}; }

/* ---- scroll bars (thin, overlay-like) ---- */
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:vertical { background: {{scroll}}; min-height: 28px; border-radius: 3px; margin: 2px; }
QScrollBar::handle:horizontal { background: {{scroll}}; min-width: 28px; border-radius: 3px; margin: 2px; }
QScrollBar::handle:hover, QScrollBar::handle:pressed { background: {{scrollHover}}; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; border: none; background: none; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QAbstractScrollArea::corner { background: transparent; }

/* ---- sliders ---- */
QSlider { min-height: 18px; }
QSlider::groove:horizontal { height: 4px; background: {{strokeStrong}}; border-radius: 2px; }
QSlider::sub-page:horizontal { background: {{accent}}; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: {{handle}}; border: 1px solid {{strokeStrong}}; }
QSlider:vertical { min-width: 18px; }
QSlider::groove:vertical { width: 4px; background: {{strokeStrong}}; border-radius: 2px; }
QSlider::add-page:vertical { background: {{accent}}; border-radius: 2px; }
QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -5px; border-radius: 7px; background: {{handle}}; border: 1px solid {{strokeStrong}}; }
QSlider::handle:hover { border-color: {{accent}}; }
QSlider::handle:horizontal:focus, QSlider::handle:vertical:focus { border: 2px solid {{accent}}; }
QSlider::add-page:horizontal, QSlider::sub-page:vertical { background: transparent; }
QSlider::sub-page:horizontal:disabled, QSlider::add-page:vertical:disabled { background: {{fgDim}}; }
QSlider::handle:disabled { background: {{bg4}}; border-color: {{stroke}}; }

/* ---- splitters ---- */
QSplitter::handle { background: {{stroke}}; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }
QSplitter::handle:hover { background: {{accent}}; }

/* ---- menus ---- */
QMenuBar { background: {{bg1}}; color: {{fg}}; }
QMenuBar::item { background: transparent; padding: 4px 10px; border-radius: {{rSm}}px; }
QMenuBar::item:selected { background: {{bg3}}; }
QMenu { background: {{menuBg}}; color: {{fg}}; border: 1px solid {{strokeStrong}}; border-radius: {{rMenu}}px; padding: 6px; }
QMenu::item { background: transparent; padding: 5px 28px 5px 12px; border-radius: {{rMd}}px; }
QMenu::item:selected { background: {{menuSel}}; }
QMenu::item:disabled { color: {{fgDim}}; }
QMenu::icon { padding-left: 8px; }
QMenu::indicator { width: 14px; height: 14px; padding-left: 6px; }
QMenu::indicator:checked { image: {{icCheckMenu}}; }
QMenu::indicator:unchecked { image: none; }
QMenu::separator { height: 1px; background: {{stroke}}; margin: 4px 8px; }
QMenu::right-arrow { width: 10px; height: 10px; }

/* ---- status bar ---- */
QStatusBar { background: {{bg1}}; color: {{fgMuted}}; border-top: 1px solid {{stroke}}; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: {{fgMuted}}; padding: 0 6px; }

/* ---- check boxes / radios ---- */
QCheckBox, QRadioButton { color: {{fg}}; spacing: 8px; }
QCheckBox:disabled, QRadioButton:disabled { color: {{fgDim}}; }
QCheckBox::indicator, QGroupBox::indicator { width: 14px; height: 14px; border: 1px solid {{fgDim}}; border-radius: {{rSm}}px; background: {{field}}; }
QCheckBox::indicator:hover, QGroupBox::indicator:hover { border-color: {{accent}}; }
QCheckBox::indicator:checked, QGroupBox::indicator:checked { background: {{accent}}; border-color: {{accent}}; image: {{icCheckOn}}; }
QCheckBox::indicator:indeterminate { background: {{accent}}; border-color: {{accent}}; image: {{icMinusOn}}; }
QCheckBox::indicator:disabled { background: {{bg3}}; border-color: {{stroke}}; }
QCheckBox:focus::indicator { border: 2px solid {{accent}}; }
QRadioButton::indicator { width: 14px; height: 14px; border: 1px solid {{fgDim}}; border-radius: 8px; background: {{field}}; }
QRadioButton::indicator:hover { border-color: {{accent}}; }
QRadioButton::indicator:checked { background: {{onAccent}}; border: 5px solid {{accent}}; width: 6px; height: 6px; }
QRadioButton::indicator:disabled { background: {{bg3}}; border-color: {{stroke}}; }
QRadioButton:focus::indicator:!checked { border: 2px solid {{accent}}; }
QRadioButton:focus { color: {{accentFg}}; }
QTabBar::tab:focus { color: {{fg}}; background: {{bg3}}; border-radius: {{rSm}}px; }

/* ---- group boxes / progress ---- */
QGroupBox { border: 1px solid {{stroke}}; border-radius: {{rLg}}px; margin-top: 20px; padding: 10px 8px 8px 8px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 8px; padding: 0 4px; color: {{fgMuted}}; font-weight: 600; }
QProgressBar { background: {{bg3}}; color: {{fg}}; border: none; border-radius: {{rSm}}px; text-align: center; min-height: 8px; }
QProgressBar::chunk { background: {{accent}}; border-radius: {{rSm}}px; }

/* ---- semantic hooks (dynamic properties) ---- */
QLabel[role="caption"] { color: {{fgMuted}}; font-size: {{fsCaption}}; }
QLabel[role="muted"] { color: {{fgMuted}}; }
QLabel[role="dim"] { color: {{fgDim}}; }
QLabel[role="title"] { font-size: {{fsTitle}}; font-weight: 600; }
QLabel[role="display"] { font-size: {{fsDisplay}}; font-weight: 600; }
QLabel[role="mono"] { font-family: "{{monoFamily}}"; font-size: {{fsMono}}; }
QLabel[tone="ok"] { color: {{ok}}; } QLabel[tone="warn"] { color: {{warn}}; font-weight: 600; }
QLabel[tone="err"] { color: {{err}}; font-weight: 600; } QLabel[tone="info"] { color: {{info}}; }
QLabel[tone="muted"] { color: {{fgMuted}}; }
QLabel[kind] { border-radius: {{rSm}}px; padding: 2px 8px; font-weight: 600; border: 1px solid transparent; }
QLabel[kind="neutral"] { background: {{bg3}}; color: {{fgMuted}}; border-color: {{stroke}}; }
QLabel[kind="accent"] { background: {{accentChip}}; color: {{accentFg}}; border-color: {{accentLine}}; }
QLabel[kind="ok"] { background: {{okTint}}; color: {{ok}}; border-color: {{okLine}}; }
QLabel[kind="warn"] { background: {{warnTint}}; color: {{warn}}; border-color: {{warnLine}}; }
QLabel[kind="err"] { background: {{errTint}}; color: {{err}}; border-color: {{errLine}}; }
QLabel[kind="info"] { background: {{infoTint}}; color: {{info}}; border-color: {{infoLine}}; }
QLabel[kind="live"] { background: {{live}}; color: #ffffff; border-color: {{live}}; }
QLabel[kind="rec"] { background: {{rec}}; color: #ffffff; border-color: {{rec}}; }
QLabel[kind="none"] { background: transparent; border-color: transparent; padding: 0; }
QFrame[surface="well"] { background: {{bg0}}; border: none; }
QFrame[surface="panel"] { background: {{bg2}}; border: 1px solid {{stroke}}; border-radius: {{rMd}}px; }
QFrame[surface="raised"] { background: {{bg3}}; border: 1px solid {{stroke}}; border-radius: {{rMd}}px; }
)QSS");
    // substitute {{token}} placeholders
    QString out;
    out.reserve(qss.size() + 2048);
    int i = 0;
    while (i < qss.size()) {
        const int a = qss.indexOf(QLatin1String("{{"), i);
        if (a < 0) { out += QStringView(qss).mid(i); break; }
        const int b = qss.indexOf(QLatin1String("}}"), a + 2);
        if (b < 0) { out += QStringView(qss).mid(i); break; }
        out += QStringView(qss).mid(i, a - i);
        const QString key = qss.mid(a + 2, b - a - 2);
        auto it = v.constFind(key);
        if (it == v.constEnd()) qWarning("Theme: unknown QSS token %s", qPrintable(key));
        else out += *it;
        i = b + 2;
    }
    return out;
}

const QFont& Theme::cachedFont(FontRole role) {
    auto& c = instance().m_fontCache;
    auto it = c.find(int(role));
    if (it == c.end()) it = c.insert(int(role), font(role));
    return *it;
}

void Theme::apply() {
    m_fontCache.clear();
    resolve();
    const Tokens& t = m_tokens;
    QPalette p;
    auto set3 = [&](QPalette::ColorRole r, const QColor& c) { p.setColor(QPalette::All, r, c); };
    set3(QPalette::Window, t.bg1);
    set3(QPalette::WindowText, t.fg);
    set3(QPalette::Base, t.bg2);
    set3(QPalette::AlternateBase, mix(t.bg2, t.fg, t.dark ? 0.025 : 0.03));
    set3(QPalette::ToolTipBase, t.bg3);
    set3(QPalette::ToolTipText, t.fg);
    set3(QPalette::PlaceholderText, t.fgDim);
    set3(QPalette::Text, t.fg);
    set3(QPalette::Button, t.bg3);
    set3(QPalette::ButtonText, t.fg);
    set3(QPalette::BrightText, t.dark ? QColor(Qt::white) : QColor(Qt::black));
    set3(QPalette::Light, t.dark ? t.bg4.lighter(130) : QColor(Qt::white));
    set3(QPalette::Midlight, t.bg4);
    set3(QPalette::Mid, t.strokeStrong);
    set3(QPalette::Dark, t.dark ? t.bg0 : t.strokeStrong.darker(120));
    set3(QPalette::Shadow, QColor(0, 0, 0, t.dark ? 160 : 60));
    set3(QPalette::Highlight, t.accent);
    set3(QPalette::HighlightedText, t.onAccent);
    set3(QPalette::Link, t.accentFg);
    set3(QPalette::LinkVisited, t.purple);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    set3(QPalette::Accent, t.accent);
#endif
    for (auto r : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText})
        p.setColor(QPalette::Disabled, r, t.fgDim);
    p.setColor(QPalette::Disabled, QPalette::Base, t.bg1);
    p.setColor(QPalette::Disabled, QPalette::Button, t.bg2);
    p.setColor(QPalette::Disabled, QPalette::Highlight, t.bg4);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, t.fgMuted);
    p.setColor(QPalette::Disabled, QPalette::PlaceholderText, t.fgDim);
    p.setColor(QPalette::Disabled, QPalette::Link, t.fgDim);

    if (qApp) {
        static MenuPolisher* polisher = nullptr;
        if (!polisher && translucentMenus()) { polisher = new MenuPolisher(qApp); qApp->installEventFilter(polisher); }
        QApplication::setPalette(p);
        qApp->setStyleSheet(styleSheet());
    }
    emit changed();
}
