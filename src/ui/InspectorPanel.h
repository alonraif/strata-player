#pragma once
#include <QWidget>
#include "analysis/MediaInfo.h"
#include "core/Player.h"

class QTreeWidget;
class QTreeWidgetItem;

class InspectorPanel : public QWidget {
    Q_OBJECT
public:
    explicit InspectorPanel(QWidget* parent = nullptr);
    void setMediaInfo(const lp::MediaInfo& info);
    void setStats(const lp::PlayerStats& s);
    void clear();
    const lp::MediaInfo& mediaInfo() const { return m_info; }

private:
    void contextMenu(const QPoint& pos);
    QTreeWidgetItem* section(const QString& title);
    void kv(QTreeWidgetItem* parent, const QString& k, const QString& v);
    QString allText() const;

    QTreeWidget* m_tree = nullptr;
    QTreeWidgetItem* m_live = nullptr;
    QTreeWidgetItem *m_lBitrate = nullptr, *m_lFrames = nullptr, *m_lSync = nullptr, *m_lHw = nullptr, *m_lPos = nullptr, *m_lQueue = nullptr;
    lp::MediaInfo m_info;
    bool m_hasInfo = false;
};
