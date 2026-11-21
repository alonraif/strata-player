#pragma once
// SourcePill: compact "what is playing" control for the toolbar - protocol tag, short source name and a state
// chip (LIVE / FILE / OPENING / ERROR). Clicking it opens a popover: a URL field (Enter opens it), the recent
// sources list below it (type to filter, Up/Down to pick, click or Enter to open), and footer links to the
// file picker and the full open-stream dialog.
//
//   auto* pill = new SourcePill;
//   pill->setHistory(QSettings().value("history").toStringList());   // real URLs, shown redacted
//   connect(pill, &SourcePill::openRequested, this, [this](const QString& url) { openSource(url); });
//   pill->setSource(url); pill->setState(tr("LIVE"), Chip::Kind::Live, "●");
//
// Credentials never reach the screen: names and history entries are passed through lp::redactUrl, and the
// real URL is kept as item data so picking a history entry opens the original.
#include <QAbstractButton>
#include <QStringList>
#include "Chip.h"

class SourcePopover;

class SourcePill : public QAbstractButton {
    Q_OBJECT
public:
    explicit SourcePill(QWidget* parent = nullptr);

    void setSource(const QString& url);       // empty = no source
    QString source() const { return m_url; }
    void setState(const QString& text, Chip::Kind kind, const QString& glyph = {});
    void setHistory(const QStringList& realUrls);
    void showPopover();

    // "clip.ts" for files, "srt://host:port" for network sources (redacted, no query).
    static QString shortName(const QString& url);
    // Upper-case protocol tag: "SRT", "UDP", "HLS", "RTMP", "NDI", ... or "FILE".
    static QString protocol(const QString& url);
    static QString redacted(const QString& url);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void openRequested(const QString& url);
    void moreOptionsRequested(const QString& currentText);
    void browseRequested();
    void clearHistoryRequested();

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:

    QString m_url, m_name, m_proto, m_stateText, m_stateGlyph;
    Chip::Kind m_stateKind = Chip::Kind::Neutral;
    QStringList m_history;
    bool m_hover = false;
    SourcePopover* m_pop = nullptr;
};
