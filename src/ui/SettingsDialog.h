#pragma once
#include <QDialog>

class QCheckBox;
class QDoubleSpinBox;

// Persistent application settings (QSettings: org LiveU / app LiveU Player).
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget* parent = nullptr);
    static bool hwaccel();
    static double prerollSeconds();
    static double openTimeout();
    static bool smoothScaling();
    static int deinterlace();            // -1 auto, 0 off, 1 always
    static void setDeinterlace(int mode);
signals:
    void changed();
private:
    void save();
    QCheckBox *m_hw, *m_smooth;
    QDoubleSpinBox *m_preroll, *m_timeout;
};
