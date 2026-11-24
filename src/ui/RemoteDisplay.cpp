#include "RemoteDisplay.h"
#include <QtGlobal>
#include <algorithm>

namespace remotedisplay {

bool displayHasHost(const QString& display) {
    return display.lastIndexOf(':') > 0;   // ":0" has the colon at 0 -> local; "" has none -> local
}

bool isRemote(const QString& lp, const QString& sshConn, const QString& sshClient, const QString& display, bool onLinux) {
    if (lp == QLatin1String("1")) return true;
    if (lp == QLatin1String("0")) return false;
    if (!onLinux) return false;
    return (!sshConn.isEmpty() || !sshClient.isEmpty()) && displayHasHost(display);
}

bool noDisplay(const QString& qpa, const QString& display, const QString& wayland, bool onLinux) {
    return onLinux && qpa.isEmpty() && display.isEmpty() && wayland.isEmpty();
}

bool detectFromEnvironment() {
#ifdef Q_OS_LINUX
    constexpr bool lin = true;
#else
    constexpr bool lin = false;
#endif
    return isRemote(qEnvironmentVariable("LP_REMOTE_DISPLAY"), qEnvironmentVariable("SSH_CONNECTION"),
                    qEnvironmentVariable("SSH_CLIENT"), qEnvironmentVariable("DISPLAY"), lin);
}

static bool g_active = false;
void setActive(bool on) { g_active = on; }
bool active() { return g_active; }

int outputWidthFor(int px) {
    const int w = (std::max(px, 1) + 31) / 32 * 32;
    return std::max(kMinOutputWidth, w);
}

} // namespace remotedisplay
