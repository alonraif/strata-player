#pragma once
#include <QString>
#include <QWidget>
#include "core/Player.h"

class QPlainTextEdit;

class ReportView : public QWidget {
    Q_OBJECT
public:
    explicit ReportView(QWidget* parent = nullptr);
    // Rebuilds the report text from the given snapshot of application state.
    void setContent(const lp::MediaInfo& info, const lp::TsSnapshot& ts, bool hasTs, const lp::PlayerStats& stats,
                    const QString& eventsCsv, const QString& source);
    QString text() const;
signals:
    void refreshRequested();
private:
    void saveTxt();
    void saveJson();
    QPlainTextEdit* m_edit;
    nlohmann::json m_json;
};
