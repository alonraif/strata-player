#pragma once
#include <QString>

class MainWindow;

// Hidden `--selftest-dialogs <dir>`: opens every dialog / popup (Open stream, Settings pages, Shortcuts, About,
// command palette), saves QWidget::grab() PNGs as <dir>/<name>-<dark|light>.png, then quits.
void runDialogSelfTest(MainWindow* w, const QString& dir);
