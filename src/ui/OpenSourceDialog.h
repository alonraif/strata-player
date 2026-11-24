#pragma once
#include <QDialog>
#include <QStringList>
#include "StreamUrl.h"
#include "core/Player.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;
class QButtonGroup;
class Segmented;
class SectionHeader;
class IconButton;

// Open stream: protocol chips + inline-validated fields -> live URL preview. The URL field is also an input:
// pasting or typing a full URL (srt://, udp://@239..., rtmp://, https://...m3u8, rtsp://, ndi://) selects the
// matching protocol and fills the fields. Recent sources and favourites (QSettings "open/favourites") sit in a
// side list. Per-open choices (hardware decoding, deinterlace) are NOT written back to the global settings
// unless "Remember as default" is ticked.
class OpenSourceDialog : public QDialog {
    Q_OBJECT
public:
    explicit OpenSourceDialog(QWidget* parent = nullptr, const QString& initialUrl = {});
    ~OpenSourceDialog() override;
    lp::OpenOptions options() const;
    QString url() const;
    // Self-test hooks: select a protocol / fill fields programmatically.
    void setProtocol(streamurl::Proto p);
    void setFields(const streamurl::Fields& f);
    bool isValid() const;

    static QStringList favourites();

public slots:
    void accept() override;

private:
    struct FieldRow {
        QWidget* box = nullptr;
        QLabel* label = nullptr;
        QLabel* err = nullptr;
        QWidget* field = nullptr;
        bool touched = false;
    };
    FieldRow makeRow(const QString& label, QWidget* field);
    streamurl::Fields fields() const;
    void applyFields(const streamurl::Fields& f);
    void selectProtocol(streamurl::Proto p, bool defaults);
    void updateVisibility();
    void rebuildUrl();
    void revalidate();
    void urlEdited(const QString& text);
    void loadUrl(const QString& url);
    void refreshSide();
    void toggleFavourite(const QString& url);
    void applyChipStyle();
    // NDI page: source combo filled live from lp::NdiDiscovery::shared()
    void startNdi();
    void ndiSourcesChanged();
    void updateNdiStatus();

    QButtonGroup* m_protoGroup = nullptr;
    QList<QToolButton*> m_protoBtns;
    QLineEdit *m_host, *m_port, *m_path, *m_latency, *m_pass, *m_url;
    QComboBox* m_iface;
    QComboBox* m_ndiSource = nullptr;      // editable; replaces the host field for NDI
    QLabel* m_ndiStatus = nullptr;
    FieldRow m_rNdi;
    int m_ndiListener = 0;
    class QTimer* m_ndiTimer = nullptr;
    FieldRow m_rHost, m_rPort, m_rPath, m_rLatency, m_rPass, m_rIface;
    QLabel *m_hint, *m_detected, *m_sideEmpty;
    IconButton *m_copy, *m_fav, *m_paste;
    QCheckBox *m_hw, *m_remember;
    QComboBox* m_deint;
    QPushButton* m_open;
    Segmented* m_sideTabs;
    QListWidget* m_sideList;
    QWidget* m_details;
    streamurl::Proto m_proto = streamurl::Proto::SrtCaller;
    bool m_updating = false;
    bool m_urlTouched = false;
    int m_deintAtOpen = -1;
    bool m_hwAtOpen = true;
};
