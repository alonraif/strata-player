#pragma once
#include <QElapsedTimer>
#include <QWidget>
#include "core/Player.h"

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTimer;
class Chip;
class StatusDot;
class IconButton;
class ElidedLabel;

// Recorder: state card (Idle / Armed with pre-roll filling / Recording / Incomplete) + settings form.
// Additive API: setPrerollBuffered(sec) lets the shell report the real pre-roll ring fill; without it the
// panel estimates the fill from the time since the source became active.
class RecorderPanel : public QWidget {
    Q_OBJECT
public:
    explicit RecorderPanel(QWidget* parent = nullptr);
    lp::RecordOptions options() const;
    void setStatus(const lp::RecordingStatus& s);
    void setPrerollSeconds(double s);
    void setPrerollBuffered(double s);   // optional: seconds currently held in the pre-roll buffer
    void setSourceActive(bool active);   // enables Start when a source is open
    bool isRecording() const { return m_recording; }
    QString dir() const;
    int splitMB() const;
    bool preroll() const;
    void applySettings(const QString& dir, int splitMB, bool preroll);   // session restore
    static QString defaultDir();   // Movies/LiveU, shared with the multiview tiles
signals:
    void startRequested();
    void stopRequested();
private:
    void chooseDir();
    void openFolder();
    void refreshState();
    QLineEdit* m_dir; QComboBox* m_split; QCheckBox* m_preroll;
    QPushButton *m_start, *m_stop;
    Chip* m_chip = nullptr;
    StatusDot* m_dot = nullptr;
    QLabel *m_title = nullptr, *m_elapsed = nullptr, *m_size = nullptr, *m_mode = nullptr, *m_warn = nullptr, *m_prerollLbl = nullptr;
    ElidedLabel* m_file = nullptr;
    QProgressBar* m_prog = nullptr;
    QTimer* m_tick = nullptr;
    lp::RecordingStatus m_status;
    QElapsedTimer m_armedClock;
    double m_prerollSec = 60, m_prerollBuf = -1;
    bool m_recording = false, m_source = false;
    QString m_lastFile;
};
