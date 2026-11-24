#pragma once
// Remote-display detection (X11 forwarding over SSH) and the process-wide "remote mode" flag.
// The decision functions are pure (environment values in, answer out) so they are unit tested.
#include <QString>

namespace remotedisplay {

// True when DISPLAY names a host ("localhost:10.0", "host:0", "10.0.0.5:1"), false for local forms (":0", ":0.0", "").
bool displayHasHost(const QString& display);

// LP_REMOTE_DISPLAY=1 forces remote, =0 forces local; otherwise remote only on Linux when SSH_CONNECTION or
// SSH_CLIENT is set and DISPLAY has a host part. `onLinux` is a parameter so the logic is testable on any host.
bool isRemote(const QString& lpRemoteDisplay, const QString& sshConnection, const QString& sshClient,
              const QString& display, bool onLinux);

// Linux only: nothing to draw on (no QT_QPA_PLATFORM, no DISPLAY, no WAYLAND_DISPLAY).
bool noDisplay(const QString& qpaPlatform, const QString& display, const QString& waylandDisplay, bool onLinux);

// Reads the real environment.
bool detectFromEnvironment();

// Process-wide flag, set once in main() before the window is created.
void setActive(bool on);
bool active();

constexpr int kDefaultMaxFps = 15;
constexpr int kMinOutputWidth = 320;

// Width cap for the decoder's RGBA output: the video widget width in device pixels, rounded up to a multiple
// of 32, never below kMinOutputWidth.
int outputWidthFor(int widgetWidthPx);

} // namespace remotedisplay
