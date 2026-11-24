#pragma once
// SourcePopover: the drop-down panel under the SourcePill. A URL / path field, the recent sources list and a
// footer with "Browse files..." and "More options...".
//
//   Field:  Enter opens the typed text (or the highlighted recent row, if the user picked one with Up/Down).
//           Typing filters the recent list (substring of the redacted URL). Esc closes.
//   List:   one row per source: type icon, short name, muted location (folder for files, redacted URL for
//           streams), a "Playing" tag on the current source. Click opens.
//   NDI:    when the NDI runtime is available, "NDI sources on the network" lists what lp::NdiDiscovery
//           finds (live); click opens ndi://<name>.
//
// Real URLs are kept in item data; only redacted text is ever painted.
#include <QStringList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

class SourcePopover : public QWidget {
    Q_OBJECT
public:
    explicit SourcePopover(QWidget* parent);
    ~SourcePopover() override;

    void setHistory(const QStringList& realUrls, const QString& currentUrl);
    void reset(const QString& currentUrl);   // field = current source (selected), filter cleared
    void popupBelow(QWidget* anchor);

    // test hooks
    QLineEdit* field() const { return m_edit; }
    QListWidget* list() const { return m_list; }
    QListWidget* ndiList() const { return m_ndiList; }
    int visibleRowCount() const;

signals:
    void openRequested(const QString& url);
    void moreOptionsRequested(const QString& currentText);
    void browseRequested();
    void clearHistoryRequested();

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void rebuildList();
    void applyFilter(const QString& text);
    void moveSelection(int delta);
    void openText();
    void openRow(int row);
    QString fieldUrl() const;
    void finish(const QString& url);
    void updateListHeight();
    void startNdi();
    void rebuildNdi();

    QStringList m_history;
    QString m_current;
    QLineEdit* m_edit = nullptr;
    QPushButton* m_openBtn = nullptr;
    QLabel* m_recentHeader = nullptr;
    QPushButton* m_clearBtn = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_noMatch = nullptr;
    QLabel* m_ndiHeader = nullptr;
    QLabel* m_ndiEmpty = nullptr;
    QListWidget* m_ndiList = nullptr;
    int m_ndiListener = 0;
    bool m_done = false;   // one open per popup: Enter + click can't both fire
};
