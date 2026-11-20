#pragma once
// Keep top-level windows inside the usable area of their screen (excludes the macOS menu bar and Dock,
// the Windows taskbar, GNOME/KDE panels). Used for first-run default sizes, restored geometry that was
// saved on a bigger/other display, and screen changes while running.
#include <QSize>

class QWidget;
class QScreen;

namespace WindowFit {

// Default size for a fresh window: `preferred`, but never more than `fraction` of the available area.
QSize defaultSize(QScreen* screen, QSize preferred, double fraction = 0.9);

// Clamp `w`'s frame (title bar included) into its screen's available geometry, shrinking it if needed
// and moving it so no edge is off-screen. If `center` is true the window is centred.
void clampToScreen(QWidget* w, bool center = false);

// Install: re-clamp after the first show (when the native frame size is known) and whenever the window
// moves to another screen or the screen's available area changes (Dock shown/hidden, resolution change).
void install(QWidget* w);

} // namespace WindowFit
