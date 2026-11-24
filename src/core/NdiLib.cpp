// NDI runtime loader (dlopen / LoadLibrary) and NdiDiscovery. See NdiLib.h.
#include "NdiLib.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include "NdiApi.h"

#if defined(LP_HAVE_NDI)
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace lp {

namespace {
double nowSec() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
} // namespace

#if defined(LP_HAVE_NDI)

namespace {

struct Loaded {
    const NDIlib_v6* api = nullptr;
    std::string status;
    std::string version;
    std::string path;
};

std::string envDir(const char* name) {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : std::string();
}

std::string joinPath(const std::string& dir, const std::string& file) {
    if (dir.empty()) return file;
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + file;
#if defined(_WIN32)
    return dir + "\\" + file;
#else
    return dir + "/" + file;
#endif
}

#if defined(__APPLE__)
std::string executableDir() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    buf.resize(strlen(buf.c_str()));
    const auto slash = buf.rfind('/');
    return slash == std::string::npos ? std::string() : buf.substr(0, slash);
}
#endif

std::vector<std::string> candidates() {
    std::vector<std::string> c;
#if defined(_WIN32)
    const char* lib = "Processing.NDI.Lib.x64.dll";
    for (const char* env : {"NDI_RUNTIME_DIR_V6", "NDI_RUNTIME_DIR_V5"})
        if (auto d = envDir(env); !d.empty()) c.push_back(joinPath(d, lib));
    c.push_back(lib); // next to the executable / PATH
#elif defined(__APPLE__)
    for (const char* env : {"NDI_RUNTIME_DIR_V6", "NDI_RUNTIME_DIR_V5"})
        if (auto d = envDir(env); !d.empty()) c.push_back(joinPath(d, "libndi.dylib"));
    const std::string exe = executableDir();
    if (!exe.empty()) {
        c.push_back(exe + "/../Frameworks/libndi.dylib"); // app bundle
        c.push_back(exe + "/../lib/libndi.dylib");
        c.push_back(exe + "/libndi.dylib");
    }
    c.push_back("/usr/local/lib/libndi.dylib"); // NDI Runtime / NDI Tools install
    c.push_back("/Library/NDI SDK for Apple/lib/macOS/libndi.dylib");
    c.push_back("/Library/NDI Advanced SDK for Apple/lib/macOS/libndi_advanced.dylib");
#else
    for (const char* env : {"NDI_RUNTIME_DIR_V6", "NDI_RUNTIME_DIR_V5"})
        if (auto d = envDir(env); !d.empty()) {
            c.push_back(joinPath(d, "libndi.so.6"));
            c.push_back(joinPath(d, "libndi.so.5"));
            c.push_back(joinPath(d, "libndi.so"));
        }
    c.push_back("libndi.so.6");
    c.push_back("libndi.so.5");
    for (const char* d : {"/usr/lib", "/usr/local/lib", "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu"}) {
        c.push_back(joinPath(d, "libndi.so.6"));
        c.push_back(joinPath(d, "libndi.so.5"));
        c.push_back(joinPath(d, "libndi.so"));
    }
#endif
    return c;
}

using LoadFn = const NDIlib_v6* (*)(void);

// "NDI SDK APPLE 14:03:18 Nov 17 2026 6.4.0.2" -> "6.4.0.2" (the last dotted number), else as is.
std::string shortVersion(const std::string& v) {
    size_t end = v.size();
    while (end > 0) {
        size_t start = v.rfind(' ', end - 1);
        start = start == std::string::npos ? 0 : start + 1;
        const std::string tok = v.substr(start, end - start);
        if (!tok.empty() && tok.find('.') != std::string::npos && tok.find_first_not_of("0123456789.") == std::string::npos) return tok;
        if (start == 0) break;
        end = start - 1;
    }
    return v;
}

Loaded loadOnce() {
    Loaded L;
    std::string lastErr;
    for (const std::string& path : candidates()) {
        LoadFn load = nullptr;
#if defined(_WIN32)
        HMODULE h = LoadLibraryA(path.c_str());
        if (!h) continue;
        load = reinterpret_cast<LoadFn>(GetProcAddress(h, "NDIlib_v6_load"));
        if (!load) load = reinterpret_cast<LoadFn>(GetProcAddress(h, "NDIlib_v5_load"));
        if (!load) {
            lastErr = path + ": no NDIlib_v6_load";
            FreeLibrary(h);
            continue;
        }
#else
        void* h = dlopen(path.c_str(), RTLD_LOCAL | RTLD_NOW);
        if (!h) {
            if (path.find('/') != std::string::npos && access(path.c_str(), F_OK) == 0) {
                const char* e = dlerror();
                lastErr = e ? e : path;
            }
            continue;
        }
        load = reinterpret_cast<LoadFn>(dlsym(h, "NDIlib_v6_load"));
        if (!load) load = reinterpret_cast<LoadFn>(dlsym(h, "NDIlib_v5_load"));
        if (!load) {
            lastErr = path + ": no NDIlib_v6_load";
            dlclose(h);
            continue;
        }
#endif
        const NDIlib_v6* api = load();
        if (!api || !api->initialize) {
            lastErr = path + ": NDIlib_v6_load failed";
            continue; // keep the library loaded: harmless
        }
        if (!api->initialize()) {
            L.status = api->is_supported_CPU && !api->is_supported_CPU() ? "NDI is not supported on this CPU" : "NDI library failed to initialize";
            return L;
        }
        L.api = api;
        L.path = path;
        L.version = shortVersion(api->version ? api->version() : "");
        L.status = "NDI Runtime " + (L.version.empty() ? std::string("loaded") : L.version) + " (" + path + ")";
        return L;
    }
    L.status = lastErr.empty() ? "NDI Runtime not installed \xE2\x80\x94 get it from ndi.video"
                               : "NDI Runtime could not be loaded (" + lastErr + ") \xE2\x80\x94 reinstall it from ndi.video";
    return L;
}

const Loaded& loaded() {
    static const Loaded L = loadOnce(); // thread-safe; never unloaded
    return L;
}

} // namespace

namespace detail {
const NDIlib_v6* ndiApi() { return loaded().api; }
} // namespace detail

bool ndiBuiltIn() { return true; }
bool ndiAvailable() { return loaded().api != nullptr; }
std::string ndiStatus() { return loaded().status; }
std::string ndiVersion() { return loaded().version; }
std::string ndiLibraryPath() { return loaded().path; }

#else // !LP_HAVE_NDI

bool ndiBuiltIn() { return false; }
bool ndiAvailable() { return false; }
std::string ndiStatus() { return "built without NDI support"; }
std::string ndiVersion() { return {}; }
std::string ndiLibraryPath() { return {}; }

#endif

// ====================================================================== NdiDiscovery

struct NdiDiscovery::Impl {
    mutable std::mutex m;
    std::condition_variable cv;
    std::thread th;
    bool running = false;
    bool stopReq = false;
    int generation = 0;        // bumped by settings changes / refresh: the thread recreates the finder
    std::string extraIps, groups;
    std::vector<NdiSourceInfo> list;
    double createdAt = 0;
    std::map<int, Listener> listeners;
    int nextId = 1;

    void notify(const std::vector<NdiSourceInfo>& l) {
        std::map<int, Listener> ls;
        {
            std::lock_guard<std::mutex> lk(m);
            ls = listeners;
        }
        for (auto& [id, fn] : ls)
            if (fn) fn(l);
    }

    void loop() {
#if defined(LP_HAVE_NDI)
        const NDIlib_v6* api = detail::ndiApi();
        NDIlib_find_instance_t finder = nullptr;
        int myGen = -1;
        while (true) {
            std::string ips, grp;
            {
                std::lock_guard<std::mutex> lk(m);
                if (stopReq) break;
                if (myGen != generation) {
                    myGen = generation;
                    ips = extraIps;
                    grp = groups;
                    if (finder) api->find_destroy(finder), finder = nullptr;
                    createdAt = nowSec();
                    list.clear();
                }
            }
            if (!finder) {
                NDIlib_find_create_t fc;
                fc.show_local_sources = true;
                fc.p_groups = grp.empty() ? nullptr : grp.c_str();
                fc.p_extra_ips = ips.empty() ? nullptr : ips.c_str();
                finder = api->find_create_v2(&fc);
                notify({});
                if (!finder) {
                    std::unique_lock<std::mutex> lk(m);
                    cv.wait_for(lk, std::chrono::seconds(2), [&] { return stopReq || myGen != generation; });
                    if (myGen == generation) myGen = -1; // retry
                    continue;
                }
            }
            api->find_wait_for_sources(finder, 250);
            uint32_t n = 0;
            const NDIlib_source_t* s = api->find_get_current_sources(finder, &n);
            std::vector<NdiSourceInfo> now;
            for (uint32_t i = 0; i < n && s; ++i) {
                NdiSourceInfo si;
                si.name = s[i].p_ndi_name ? s[i].p_ndi_name : "";
                si.urlAddress = s[i].p_url_address ? s[i].p_url_address : "";
                if (!si.name.empty()) now.push_back(std::move(si));
            }
            std::sort(now.begin(), now.end(), [](const NdiSourceInfo& a, const NdiSourceInfo& b) { return a.name < b.name; });
            bool changed = false;
            {
                std::lock_guard<std::mutex> lk(m);
                if (myGen != generation) continue; // settings changed meanwhile: rebuild first
                if (now != list) list = now, changed = true;
            }
            cv.notify_all();
            if (changed) notify(now);
        }
        if (finder) api->find_destroy(finder);
#endif
    }
};

NdiDiscovery::NdiDiscovery() : d(std::make_unique<Impl>()) {}
NdiDiscovery::~NdiDiscovery() { stop(); }

NdiDiscovery& NdiDiscovery::shared() {
    static NdiDiscovery* inst = [] {
        auto* p = new NdiDiscovery; // intentionally leaked; stopped at exit (before the NDI library tears down)
        std::atexit([] { NdiDiscovery::shared().stop(); });
        return p;
    }();
    return *inst;
}

bool NdiDiscovery::start() {
    if (!ndiAvailable()) return false;
    std::lock_guard<std::mutex> lk(d->m);
    if (d->running) return true;
    if (d->th.joinable()) d->th.join();
    d->stopReq = false;
    d->running = true;
    d->createdAt = nowSec();
    ++d->generation;
    d->th = std::thread([this] { d->loop(); });
    return true;
}

void NdiDiscovery::stop() {
    {
        std::lock_guard<std::mutex> lk(d->m);
        if (!d->running && !d->th.joinable()) return;
        d->stopReq = true;
        d->running = false;
    }
    d->cv.notify_all();
    if (d->th.joinable() && d->th.get_id() != std::this_thread::get_id()) d->th.join();
}

bool NdiDiscovery::running() const {
    std::lock_guard<std::mutex> lk(d->m);
    return d->running;
}

void NdiDiscovery::setExtraIps(const std::string& ips) {
    std::string clean;
    for (char c : ips) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        clean += c == ';' ? ',' : c;
    }
    std::lock_guard<std::mutex> lk(d->m);
    if (clean == d->extraIps) return;
    d->extraIps = clean;
    ++d->generation;
    d->cv.notify_all();
}

void NdiDiscovery::setGroups(const std::string& groups) {
    std::lock_guard<std::mutex> lk(d->m);
    if (groups == d->groups) return;
    d->groups = groups;
    ++d->generation;
    d->cv.notify_all();
}

std::string NdiDiscovery::extraIps() const {
    std::lock_guard<std::mutex> lk(d->m);
    return d->extraIps;
}

void NdiDiscovery::refresh() {
    std::lock_guard<std::mutex> lk(d->m);
    ++d->generation;
    d->cv.notify_all();
}

std::vector<NdiSourceInfo> NdiDiscovery::sources() const {
    std::lock_guard<std::mutex> lk(d->m);
    return d->list;
}

double NdiDiscovery::searchingSeconds() const {
    std::lock_guard<std::mutex> lk(d->m);
    return d->running ? nowSec() - d->createdAt : 0;
}

bool NdiDiscovery::waitFor(const std::string& needle, double timeoutSec, std::vector<NdiSourceInfo>* out) {
    const double until = nowSec() + std::max(0.0, timeoutSec);
    std::unique_lock<std::mutex> lk(d->m);
    auto found = [&] {
        if (needle.empty()) return !d->list.empty();
        for (auto& s : d->list)
            if (s.name.find(needle) != std::string::npos) return true;
        return false;
    };
    while (!found() && d->running) {
        const double left = until - nowSec();
        if (left <= 0) break;
        d->cv.wait_for(lk, std::chrono::milliseconds((int)std::min(left * 1000.0, 300.0) + 1));
    }
    if (out) *out = d->list;
    return found();
}

int NdiDiscovery::addListener(Listener l) {
    std::lock_guard<std::mutex> lk(d->m);
    const int id = d->nextId++;
    d->listeners[id] = std::move(l);
    return id;
}

void NdiDiscovery::removeListener(int id) {
    std::lock_guard<std::mutex> lk(d->m);
    d->listeners.erase(id);
}

} // namespace lp
