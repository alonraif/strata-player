#pragma once
#include <QDialog>
#include <functional>

class QListWidget;
class QStackedWidget;

// Broadcast of immediately-applied preference changes (all main windows listen).
class SettingsNotifier : public QObject {
    Q_OBJECT
signals:
    void changed();                                  // any preference
    void overlayChanged(const QString& id, bool on); // "timecode" "scte" "captions" "format" "safeAreas" "centerCross"
    void deinterlaceChanged(int mode);               // -1 auto, 0 off, 1 always
    void recorderChanged();                          // folder / pre-roll / split
    void audioChanged();                             // loudness target / meter scale
};

// Preferences window: sidebar + pages, no OK/Cancel - every change is stored in QSettings and broadcast via
// notifier() right away. Non-modal singleton (SettingsDialog::showSettings); remembers its geometry.
// Also hosts the static accessors for the persistent settings (QSettings: org LiveU / app Strata Player).
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    enum Page { General, Playback, Recording, Audio, Overlays, Shortcuts };

    // Show (create on first use) the single preferences window over `parent`. `openShortcuts` is run by the
    // Shortcuts page link. `page` < 0 keeps the last page.
    static SettingsDialog* showSettings(QWidget* parent, std::function<void()> openShortcuts = {}, int page = -1);
    static SettingsNotifier& notifier();
    void setPage(int page);
    int page() const;

    static bool hwaccel();
    static void setHwaccel(bool on);
    static double prerollSeconds();
    static double openTimeout();
    static QString ndiExtraIps();        // "settings/ndiExtraIps": comma separated, applied to NDI discovery
    static bool startNdiDiscovery();     // start the shared lp::NdiDiscovery with these settings (false: NDI unavailable)
    static bool smoothScaling();
    static int remoteMaxFps();           // "settings/remoteMaxFps" (default 15): displayed fps cap in remote-display mode
    static int deinterlace();            // -1 auto, 0 off, 1 always
    static void setDeinterlace(int mode);
    static QString recordDir();          // "recorder/dir" (default RecorderPanel::defaultDir())
    static int recordSplitMB();          // "recorder/splitMB" (0 = no split)
    static double loudnessTargetLufs();  // "audio/target" id (or "custom" + "audio/targetCustom"), in LUFS
    static int meterScale();             // "audio/scale": 9 or 18
    static bool overlayDefault(const QString& id);

    explicit SettingsDialog(QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    QWidget* buildPage(int page);
    void reload();                       // refresh controls from QSettings (menu toggles change them too)
    QListWidget* m_side = nullptr;
    QStackedWidget* m_stack = nullptr;
    std::function<void()> m_openShortcuts;
    std::function<void()> m_reload;
    bool m_loading = false;
};
