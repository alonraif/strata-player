#pragma once
#include <QDialog>

// About Strata Player: icon, name, version, FFmpeg / Qt / platform build info, third-party licences and a
// "Copy diagnostics" button that puts a plain-text version report on the clipboard (for support tickets).
class AboutDialog : public QDialog {
    Q_OBJECT
public:
    explicit AboutDialog(QWidget* parent = nullptr);
    // Plain-text diagnostics: app / FFmpeg / Qt / OS / build type / screen info.
    static QString diagnostics();
};
