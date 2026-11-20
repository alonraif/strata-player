#pragma once
#include <QWidget>
#include "core/Player.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

class RecorderPanel : public QWidget {
    Q_OBJECT
public:
    explicit RecorderPanel(QWidget* parent = nullptr);
    lp::RecordOptions options() const;
    void setStatus(const lp::RecordingStatus& s);
    void setPrerollSeconds(double s);
    void setSourceActive(bool active);   // enables Start when a source is open
    bool isRecording() const { return m_recording; }
    QString dir() const;
    int splitMB() const;
    bool preroll() const;
    void applySettings(const QString& dir, int splitMB, bool preroll);   // session restore
signals:
    void startRequested();
    void stopRequested();
private:
    void chooseDir();
    void openFolder();
    QLineEdit* m_dir; QComboBox* m_split; QCheckBox* m_preroll;
    QPushButton *m_start, *m_stop;
    QLabel *m_mode, *m_file, *m_bytes, *m_dur;
    bool m_recording = false, m_source = false;
    QString m_lastFile;
};
