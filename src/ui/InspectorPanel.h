#pragma once
#include <QHash>
#include <QWidget>
#include "analysis/MediaInfo.h"
#include "core/Player.h"

class QFrame;
class QLabel;
class QLineEdit;
class QMenu;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;
class EmptyState;
class IconButton;
class FlowLayout;

class InspectorPanel : public QWidget {
    Q_OBJECT
public:
    explicit InspectorPanel(QWidget* parent = nullptr);
    void setMediaInfo(const lp::MediaInfo& info);
    void setStats(const lp::PlayerStats& s);
    void clear();
    const lp::MediaInfo& mediaInfo() const { return m_info; }

public slots:
    void copyAsText();   // raw MediaInfo text (same as the old "Copy as text")
    void copyAsJson();   // raw MediaInfo JSON (same as the old "Copy JSON")

private:
    void contextMenu(const QPoint& pos);
    QTreeWidgetItem* section(const QString& title);
    // Adds a row. `display` is shown, `raw` is what copy uses and is appended to the tooltip when it differs.
    QTreeWidgetItem* kv(QTreeWidgetItem* parent, const QString& k, const QString& display, const QString& raw = {},
                        const QString& tip = {});
    void rebuildSummary();
    void fitColumns();
    void applyFilter();
    void applyRowStyle();
    void copySelection();
    QString allText() const;
    QString rawText(QTreeWidgetItem* it) const;

    QStackedWidget* m_stack = nullptr;
    EmptyState* m_empty = nullptr;
    QLineEdit* m_filter = nullptr;
    IconButton* m_copyBtn = nullptr;
    QFrame* m_card = nullptr;
    QLabel* m_headline = nullptr;
    QWidget* m_chipHost = nullptr;
    FlowLayout* m_chips = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTreeWidgetItem* m_live = nullptr;
    QTreeWidgetItem *m_lBitrate = nullptr, *m_lFrames = nullptr, *m_lSync = nullptr, *m_lHw = nullptr, *m_lPos = nullptr, *m_lQueue = nullptr;
    QHash<QString, bool> m_expanded;   // section title -> open (survives rebuilds and filtering)
    bool m_filtering = false;
    bool m_building = false;
    lp::MediaInfo m_info;
    bool m_hasInfo = false;
};
