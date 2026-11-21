#include "SessionManager.h"
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>

QJsonObject SessionData::toJson() const {
    QJsonObject o;
    o["format"] = "strata-player-session";
    o["version"] = 1;
    o["source"] = source;
    o["open_options"] = QJsonObject{{"hwaccel", hwaccel}};
    o["window_geometry"] = QString::fromLatin1(geometry.toBase64());
    o["dock_state"] = QString::fromLatin1(dockState.toBase64());
    o["layout_version"] = layoutVersion;
    o["tab"] = tab;
    if (!workspace.isEmpty()) o["workspace"] = workspace;
    QJsonObject ov;
    for (auto it = overlays.begin(); it != overlays.end(); ++it) ov[it.key()] = it.value();
    o["overlays"] = ov;
    o["recorder"] = QJsonObject{{"dir", recorderDir}, {"split_mb", recorderSplitMB}, {"preroll", recorderPreroll}};
    return o;
}

bool SessionData::fromJson(const QJsonObject& o, SessionData& s) {
    const QString fmt = o.value("format").toString();
    if (fmt != "strata-player-session" && fmt != "liveu-player-session") return false;   // pre-rename files too
    s = SessionData();
    s.source = o.value("source").toString();
    s.hwaccel = o.value("open_options").toObject().value("hwaccel").toBool(true);
    s.geometry = QByteArray::fromBase64(o.value("window_geometry").toString().toLatin1());
    s.dockState = QByteArray::fromBase64(o.value("dock_state").toString().toLatin1());
    s.layoutVersion = o.value("layout_version").toInt();
    s.tab = o.value("tab").toInt();
    s.workspace = o.value("workspace").toString();
    const QJsonObject ov = o.value("overlays").toObject();
    for (auto it = ov.begin(); it != ov.end(); ++it) s.overlays[it.key()] = it.value().toBool();
    const QJsonObject r = o.value("recorder").toObject();
    s.recorderDir = r.value("dir").toString();
    s.recorderSplitMB = r.value("split_mb").toInt();
    s.recorderPreroll = r.value("preroll").toBool(true);
    return true;
}

bool SessionManager::save(const QString& path, const SessionData& s, QString* err) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) { if (err) *err = f.errorString(); return false; }
    f.write(QJsonDocument(s.toJson()).toJson(QJsonDocument::Indented));
    if (!f.commit()) { if (err) *err = f.errorString(); return false; }
    return true;
}

bool SessionManager::load(const QString& path, SessionData& s, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { if (err) *err = f.errorString(); return false; }
    QJsonParseError pe;
    const QJsonDocument d = QJsonDocument::fromJson(f.readAll(), &pe);
    if (d.isNull() || !d.isObject()) { if (err) *err = pe.errorString(); return false; }
    if (!SessionData::fromJson(d.object(), s)) { if (err) *err = "not a Strata Player session file"; return false; }
    return true;
}

void SessionManager::rememberLastSource(const QString& url, bool hwaccel) {
    QSettings st;
    st.setValue("session/lastSource", url);
    st.setValue("session/lastHwaccel", hwaccel);
}

bool SessionManager::lastSource(QString& url, bool& hwaccel) {
    QSettings st;
    url = st.value("session/lastSource").toString();
    hwaccel = st.value("session/lastHwaccel", true).toBool();
    return !url.isEmpty();
}
