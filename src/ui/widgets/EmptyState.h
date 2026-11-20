#pragma once
// EmptyState: centred placeholder for panels with nothing to show - a 48 px icon (fgDim), a title, an optional
// subtitle and an optional primary action button.
//
//   auto* e = new EmptyState("radio", tr("No SCTE-35 yet"), tr("Cues appear here as they arrive."));
//   e->setAction(tr("Open source..."), [this] { openDialog(); });
//   stack->addWidget(e);
#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;

class EmptyState : public QWidget {
    Q_OBJECT
public:
    explicit EmptyState(QWidget* parent = nullptr);
    EmptyState(const QString& iconName, const QString& title, const QString& subtitle = {}, QWidget* parent = nullptr);

    void setIconName(const QString& name);
    void setTitle(const QString& t);
    void setSubtitle(const QString& s);       // empty hides it
    // Primary button; empty text hides it. The callback (optional) runs on click, as does actionTriggered().
    void setAction(const QString& text, std::function<void()> cb = {});
    QPushButton* actionButton() const { return m_btn; }

signals:
    void actionTriggered();

private:
    void refreshIcon();
    QLabel *m_icon = nullptr, *m_title = nullptr, *m_sub = nullptr;
    QPushButton* m_btn = nullptr;
    QString m_iconName;
    std::function<void()> m_cb;
};
