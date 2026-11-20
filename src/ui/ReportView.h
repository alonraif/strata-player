#pragma once
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include <functional>
#include "core/Player.h"

class QLabel;
class QTextBrowser;
class QPlainTextEdit;
class QStackedWidget;
class QTimer;
class EmptyState;
class IconButton;
class Segmented;

class ReportView : public QWidget {
    Q_OBJECT
public:
    // Everything the report is built from.
    struct Snapshot {
        lp::MediaInfo info;
        lp::TsSnapshot ts;
        bool hasTs = false;
        lp::PlayerStats stats;
        QString eventsCsv;
        QString source;     // redacted source (empty = nothing loaded)
    };

    explicit ReportView(QWidget* parent = nullptr);

    // Preferred wiring: give the view a way to pull the CURRENT application state. The view then refreshes
    // itself when shown, on refresh(), and (debounced) after invalidate().
    void setProvider(std::function<Snapshot()> provider);
    // Legacy push API: stores the snapshot and renders it.
    void setContent(const lp::MediaInfo& info, const lp::TsSnapshot& ts, bool hasTs, const lp::PlayerStats& stats,
                    const QString& eventsCsv, const QString& source);
    QString text() const;   // full plain-text report (what .txt saves / File > Export writes), built on demand
    // Cheap live update: only the statistics section changes; re-rendered at most every 1.5 s while visible.
    void setStats(const lp::PlayerStats& stats);

public slots:
    // Re-pulls the state (provider) and re-renders. Without a provider emits refreshRequested() so the owner
    // can call setContent().
    void refresh();
    // The source / media info / TS data changed: re-render soon if visible, otherwise on next show.
    void invalidate();

signals:
    void refreshRequested();

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    struct Section {
        QString title;
        QVector<QPair<QString, QString>> kv;
        QStringList head;          // optional table header
        QVector<QStringList> rows; // table rows (first column rendered mono)
        QString note;              // muted paragraph
    };
    void render(const Snapshot& s);
    void renderViews();                                   // from m_snap: sections, plain view, rendered view
    QString buildText(int maxEventRows) const;           // < 0: all event rows
    nlohmann::json buildJson() const;
    void rebuildHtml();
    void applyMode();
    QString buildHtml() const;
    QString buildMarkdown() const;
    void saveAs(const QString& ext);
    void copyText();

    QStackedWidget* m_stack = nullptr;
    EmptyState* m_empty = nullptr;
    QTextBrowser* m_browser = nullptr;
    QPlainTextEdit* m_plain = nullptr;
    Segmented* m_mode = nullptr;
    IconButton *m_refreshBtn = nullptr, *m_copyBtn = nullptr, *m_saveBtn = nullptr;
    QTimer* m_debounce = nullptr;
    QTimer* m_live = nullptr;
    std::function<Snapshot()> m_provider;
    Snapshot m_snap;
    bool m_statsDirty = false;
    QString m_html;
    bool m_hasSource = false;
    bool m_dirty = true;
    QVector<Section> m_sections;
};
