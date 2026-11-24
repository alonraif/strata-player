#pragma once
// NDI runtime loader + source discovery. No Qt, no NDI SDK types: the GUI and CLI use this header
// whether or not the build has NDI support (LP_HAVE_NDI, set when LP_NDI_SDK_DIR is configured).
//
// The NDI library is never linked: it is loaded at run time (dlopen / LoadLibrary) from the NDI
// Runtime install, so the application runs (without NDI) on machines that don't have it.
// Search order: $NDI_RUNTIME_DIR_V6, $NDI_RUNTIME_DIR_V5, then the platform defaults
//   macOS  : /usr/local/lib/libndi.dylib, the NDI SDK's lib/macOS, the app bundle's Frameworks/lib dir
//   Linux  : libndi.so.6 / libndi.so.5 (loader path), /usr/lib, /usr/local/lib
//   Windows: Processing.NDI.Lib.x64.dll in the runtime dir
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lp {

constexpr const char* kNdiToolsUrl = "https://ndi.video/tools/";
constexpr const char* kNdiTrademark = "NDI\xC2\xAE is a registered trademark of Vizrt NDI AB.";

bool ndiBuiltIn();          // compiled with the NDI SDK headers
bool ndiAvailable();        // runtime library loaded + initialized (loads on first call; thread-safe)
std::string ndiStatus();    // human readable: "NDI Runtime 6.x (path)" or the reason it is unavailable
std::string ndiVersion();   // NDIlib_version() text, "" when unavailable
std::string ndiLibraryPath(); // the file that was loaded, "" when unavailable

struct NdiSourceInfo {
    std::string name;       // "MACHINE (Source)" - what ndi://<name> connects to
    std::string urlAddress; // "192.168.1.10:5961"
    bool operator==(const NdiSourceInfo& o) const { return name == o.name && urlAddress == o.urlAddress; }
};

// Background mDNS / discovery-server finder (NDIlib_find_*). Thread-safe. Callbacks run on the
// discovery thread (the GUI marshals them to its own thread).
class NdiDiscovery {
public:
    NdiDiscovery();
    ~NdiDiscovery();                     // stops and joins
    NdiDiscovery(const NdiDiscovery&) = delete;
    NdiDiscovery& operator=(const NdiDiscovery&) = delete;

    // Process-wide instance (GUI): started lazily by the first start(); stopped at exit.
    static NdiDiscovery& shared();

    bool start();                        // false if NDI is unavailable (see ndiStatus())
    void stop();
    bool running() const;
    // Comma separated extra IPs / discovery hosts (NDIlib_find_create_t::p_extra_ips) and groups.
    // Changing them recreates the finder.
    void setExtraIps(const std::string& ips);
    void setGroups(const std::string& groups);
    std::string extraIps() const;
    void refresh();                      // recreate the finder (forget stale sources)

    std::vector<NdiSourceInfo> sources() const;
    double searchingSeconds() const;     // time since the finder was (re)created
    // Blocks until a source whose name contains `needle` (any source if empty) shows up.
    bool waitFor(const std::string& needle, double timeoutSec, std::vector<NdiSourceInfo>* out = nullptr);

    using Listener = std::function<void(const std::vector<NdiSourceInfo>&)>;
    int addListener(Listener l);         // called on every change of the source list
    void removeListener(int id);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace lp
