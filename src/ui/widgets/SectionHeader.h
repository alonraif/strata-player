#pragma once
// SectionHeader: a collapsible section header row - chevron + title + optional trailing widgets - that
// shows/hides a content widget and remembers its open/closed state in QSettings.
//
//   auto* h = new SectionHeader(tr("Video"), "inspector/section/video");
//   h->setContent(videoTree);                 // shown when expanded
//   h->addTrailingWidget(new IconButton("copy", tr("Copy"), h));
//   layout->addWidget(h); layout->addWidget(videoTree);
//   // or: layout->addWidget(SectionHeader::wrap(tr("Video"), videoTree, "inspector/section/video"));
//
// Click anywhere on the row (except trailing widgets), or press Space/Enter while focused, to toggle.
#include <QWidget>

class QHBoxLayout;
class QLabel;

class SectionHeader : public QWidget {
    Q_OBJECT
public:
    // settingsKey empty = not persisted. defaultExpanded is used when nothing is stored yet.
    explicit SectionHeader(const QString& title, const QString& settingsKey = {}, bool defaultExpanded = true,
                           QWidget* parent = nullptr);

    void setTitle(const QString& t);
    QString title() const;
    void setContent(QWidget* w);              // not reparented; just shown/hidden
    QWidget* content() const { return m_content; }
    void addTrailingWidget(QWidget* w);
    bool isExpanded() const { return m_expanded; }

    // Convenience: a container holding [header, content] in a zero-margin QVBoxLayout.
    static QWidget* wrap(const QString& title, QWidget* content, const QString& settingsKey = {},
                         bool defaultExpanded = true, SectionHeader** headerOut = nullptr);

    QSize sizeHint() const override;

public slots:
    void setExpanded(bool on);
    void toggle() { setExpanded(!m_expanded); }

signals:
    void toggled(bool expanded);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    void refreshChevron();
    QLabel* m_chev = nullptr;
    QLabel* m_title = nullptr;
    QHBoxLayout* m_trailing = nullptr;
    QWidget* m_content = nullptr;
    QString m_key;
    bool m_expanded = true;
    bool m_hover = false;
};
