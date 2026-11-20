#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

// Serializable snapshot of a window's state (.lpsession JSON). Pure data + file I/O.
struct SessionData {
    QString source;               // URL / path, may be empty
    bool hwaccel = true;
    QByteArray geometry;          // QMainWindow::saveGeometry
    QByteArray dockState;         // QMainWindow::saveState
    int layoutVersion = 0;
    int tab = 0;                  // central page (0 player, 1 TS, 2 graphs, 3 report)
    QString workspace;            // workspace id ("watch", "analyze", ...), empty in old files
    QMap<QString, bool> overlays; // keyed by stable id ("timecode", "scte", ...)
    QString recorderDir;
    int recorderSplitMB = 0;
    bool recorderPreroll = true;

    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& o, SessionData& out);
};

class SessionManager {
public:
    static bool save(const QString& path, const SessionData& s, QString* err = nullptr);
    static bool load(const QString& path, SessionData& s, QString* err = nullptr);
    // "last source" is kept in QSettings (reopened only on explicit user request)
    static void rememberLastSource(const QString& url, bool hwaccel);
    static bool lastSource(QString& url, bool& hwaccel);
};
