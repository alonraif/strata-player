#pragma once
#include <QDialog>
#include "core/Player.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QFormLayout;

class OpenSourceDialog : public QDialog {
    Q_OBJECT
public:
    explicit OpenSourceDialog(QWidget* parent = nullptr, const QString& initialUrl = {});
    lp::OpenOptions options() const;
    QString url() const;

private:
    void rebuild();
    void presetChanged();
    void setRowVisible(QWidget* w, bool v);

    QComboBox *m_preset, *m_mode, *m_iface;
    QLineEdit *m_host, *m_path, *m_pass, *m_url;
    QSpinBox *m_port, *m_latency;
    QCheckBox *m_hw;
    QComboBox *m_deint;
    QFormLayout* m_form;
    QLabel* m_hint;
    bool m_updating = false;
};
