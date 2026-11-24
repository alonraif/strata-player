// strata-cli: headless probe / record / dump-events front end for lp::Player (no Qt).
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "NdiLib.h"
#include "Player.h"
extern "C" {
#include <libavutil/log.h>
}

#ifndef LP_VERSION_STRING
#define LP_VERSION_STRING "0.1.0"
#endif

using nlohmann::json;

namespace {

std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

void usage() {
    std::cerr << "usage:\n"
                 "  strata-cli --version\n"
                 "  strata-cli --probe <url> [--json] [--timeout <sec>]\n"
                 "  strata-cli --record <url> --out <dir> --duration <sec> [--split-bytes N] [--no-preroll] [--file name]\n"
                 "  strata-cli --dump-events <url> [--duration <sec>] [--fast] [--no-video] [--no-audio]\n"
                 "  strata-cli --ndi-list [--ndi-wait <sec>] [--ndi-extra-ips <ip,ip...>] [--json]\n"
                 "             (prints <name>\\t<url address> per discovered NDI source; exit 3 if NDI is unavailable)\n"
                 "common: [--no-hwaccel] [--timeout <sec>] [--preroll <sec>] [--opt key=value]... [--verbose]\n";
}

json numOrNull(double v) { return std::isnan(v) || std::isinf(v) ? json(nullptr) : json(v); }

json statsToJson(const lp::PlayerStats& s) {
    return json{{"input_bitrate_bps", s.inputBitrateBps},
                {"bytes_read", s.bytesRead},
                {"video_frames_decoded", s.videoFramesDecoded},
                {"video_frames_presented", s.videoFramesPresented},
                {"video_frames_dropped", s.videoFramesDropped},
                {"audio_frames_decoded", s.audioFramesDecoded},
                {"decode_errors", s.decodeErrors},
                {"av_sync_ms", numOrNull(s.avSyncMs)},
                {"video_queue_sec", s.videoQueueSec},
                {"audio_buffered_sec", s.audioBufferedSec},
                {"hwaccel", s.hwaccel},
                {"position", numOrNull(s.position)},
                {"wallclock", s.wallclock}};
}

json floats(const std::vector<float>& v) {
    json a = json::array();
    for (float f : v) a.push_back(std::isfinite(f) ? json(f) : json(-120.0));
    return a;
}

json metersToJson(const lp::MeterSnapshot& m) {
    return json{{"channels", m.channels},
                {"sample_rate", m.sampleRate},
                {"channel_names", m.channelNames},
                {"peak_db", floats(m.peakDb)},
                {"rms_db", floats(m.rmsDb)},
                {"true_peak_db", floats(m.truePeakDb)},
                {"momentary_lufs", std::isfinite(m.momentaryLufs) ? m.momentaryLufs : -120.0f},
                {"short_term_lufs", std::isfinite(m.shortTermLufs) ? m.shortTermLufs : -120.0f},
                {"integrated_lufs", std::isfinite(m.integratedLufs) ? m.integratedLufs : -120.0f},
                {"lra", std::isfinite(m.lra) ? m.lra : 0.0f},
                {"phase_correlation", std::isfinite(m.phaseCorrelation) ? m.phaseCorrelation : 0.0f}};
}

json recordingToJson(const lp::RecordingStatus& r) {
    return json{{"active", r.active},       {"raw_mode", r.rawMode},           {"current_file", r.currentFile},
                {"bytes_written", r.bytesWritten}, {"seconds", r.seconds}, {"file_count", r.fileCount},
                {"dropped_packets", r.droppedPackets}, {"dropped_bytes", r.droppedBytes}};
}

class CliListener : public lp::IPlayerListener {
public:
    explicit CliListener(bool printEvents) : printEvents_(printEvents) {}
    void onState(lp::PlayerState s, const std::string& msg) override {
        std::lock_guard<std::mutex> lk(m_);
        state_ = s;
        if (s == lp::PlayerState::Error) error_ = msg;
    }
    void onEvent(const lp::AnalysisEvent& ev) override {
        if (!printEvents_) return;
        const std::string line = ev.toJson().dump(-1, ' ', false, json::error_handler_t::replace);
        std::lock_guard<std::mutex> lk(m_);
        std::fputs(line.c_str(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    }
    void onVideoFrame(std::shared_ptr<const lp::VideoFrame>) override { ++videoFrames; }
    void onAudio(std::shared_ptr<const lp::AudioBlock>) override { ++audioBlocks; }

    lp::PlayerState state() {
        std::lock_guard<std::mutex> lk(m_);
        return state_;
    }
    std::string error() {
        std::lock_guard<std::mutex> lk(m_);
        return error_;
    }
    std::atomic<uint64_t> videoFrames{0}, audioBlocks{0};

private:
    bool printEvents_;
    std::mutex m_;
    lp::PlayerState state_ = lp::PlayerState::Idle;
    std::string error_;
};

struct Args {
    std::string mode, url, outDir, fileName, ndiExtraIps;
    double ndiWait = 3;
    bool verbose = false;
    bool json = false, fast = false, noPreroll = false, hwaccel = true, video = true, audio = true;
    double duration = -1, timeout = 10, preroll = 60;
    uint64_t splitBytes = 0;
    std::map<std::string, std::string> avopts;
};

// Waits until the player ends/errors, the duration elapses or SIGINT. Returns false on open error.
bool runUntilDone(lp::Player& p, CliListener& l, double duration, double openTimeout) {
    const auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    while (!g_stop) {
        const lp::PlayerState s = l.state();
        if (s == lp::PlayerState::Error) return false;
        if (s == lp::PlayerState::Ended) break;
        if (duration > 0 && elapsed() >= duration) break;
        if (s == lp::PlayerState::Opening && elapsed() > openTimeout + 5) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

int cmdNdiList(const Args& a) {
    if (!lp::ndiAvailable()) {
        std::cerr << "error: NDI unavailable: " << lp::ndiStatus() << "\n";
        return 3;
    }
    lp::NdiDiscovery disc;
    disc.setExtraIps(a.ndiExtraIps);
    disc.start();
    // Sources trickle in over mDNS: collect for the whole wait period (Ctrl-C stops early).
    const auto t0 = std::chrono::steady_clock::now();
    while (!g_stop && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < a.ndiWait)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const std::vector<lp::NdiSourceInfo> list = disc.sources();
    disc.stop();
    if (a.json) {
        json arr = json::array();
        for (auto& s : list) arr.push_back({{"name", s.name}, {"url_address", s.urlAddress}, {"url", "ndi://" + s.name}});
        std::cout << json{{"ndi_runtime", lp::ndiVersion()}, {"sources", arr}}.dump(2, ' ', false, json::error_handler_t::replace) << "\n";
    } else {
        for (auto& s : list) std::cout << s.name << "\t" << s.urlAddress << "\n";
    }
    std::cerr << list.size() << " NDI source(s) found\n";
    return 0;
}

int cmdProbe(const Args& a) {
    lp::MediaInfo mi;
    std::string err;
    if (!lp::probe(a.url, mi, &err, a.timeout)) {
        std::cerr << "error: " << err << "\n";
        return 2;
    }
    if (a.json) std::cout << mi.toJson().dump(2, ' ', false, json::error_handler_t::replace) << "\n";
    else std::cout << mi.toText() << "\n";
    return 0;
}

lp::OpenOptions baseOpen(const Args& a) {
    lp::OpenOptions o;
    o.url = a.url;
    o.hwaccel = a.hwaccel;
    o.convertRgba = false;
    o.openTimeoutSec = a.timeout;
    o.avOptions = a.avopts;
    o.prerollSeconds = a.preroll;
    return o;
}

int cmdRecord(const Args& a) {
    if (a.outDir.empty() || a.duration <= 0) {
        std::cerr << "error: --record needs --out <dir> and --duration <sec>\n";
        return 1;
    }
    CliListener l(false);
    lp::Player p(&l, lp::makeNullAudioOutput(false));
    lp::OpenOptions o = baseOpen(a);
    o.decodeVideo = false;
    o.decodeAudio = false;
    o.realtime = true;
    if (!p.open(o)) {
        std::cerr << "error: " << (l.error().empty() ? "cannot open" : l.error()) << "\n";
        return 2;
    }
    lp::RecordOptions ro;
    ro.directory = a.outDir;
    ro.fileName = a.fileName;
    ro.splitBytes = a.splitBytes;
    ro.includePreroll = !a.noPreroll;
    std::string err;
    if (!p.startRecording(ro, &err)) {
        std::cerr << "error: " << err << "\n";
        p.close();
        return 3;
    }
    const bool ok = runUntilDone(p, l, a.duration, a.timeout);
    p.stopRecording();
    const lp::RecordingStatus rs = p.recordingStatus();
    const std::string openErr = l.error();
    p.close();
    if (!ok) {
        std::cerr << "error: " << (openErr.empty() ? "open timeout" : openErr) << "\n";
        return 2;
    }
    std::cout << recordingToJson(rs).dump(2, ' ', false, json::error_handler_t::replace) << "\n";
    return rs.bytesWritten > 0 ? 0 : 4;
}

int cmdDumpEvents(const Args& a) {
    CliListener l(true);
    lp::Player p(&l, lp::makeNullAudioOutput(!a.fast));
    lp::OpenOptions o = baseOpen(a);
    o.realtime = !a.fast;
    o.decodeVideo = a.video;
    o.decodeAudio = a.audio;
    if (!p.open(o)) {
        std::cerr << "error: " << (l.error().empty() ? "cannot open" : l.error()) << "\n";
        return 2;
    }
    const bool ok = runUntilDone(p, l, a.duration, a.timeout);
    if (!ok) {
        const std::string e = l.error();
        p.close();
        std::cerr << "error: " << (e.empty() ? "open timeout" : e) << "\n";
        return 2;
    }
    const lp::MediaInfo info = p.info();
    const lp::PlayerStats stats = p.stats();
    const lp::MeterSnapshot meters = p.audioMeters();
    json ts = p.isTsSource() ? p.tsSnapshot().toJson() : json(nullptr);
    p.close();
    json summary{{"info", info.toJson()},
                 {"ts", ts},
                 {"stats", statsToJson(stats)},
                 {"meters", metersToJson(meters)},
                 {"video_frames", l.videoFrames.load()},
                 {"audio_frames", l.audioBlocks.load()}};
    std::cout << json{{"summary", summary}}.dump(-1, ' ', false, json::error_handler_t::replace) << "\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    Args a;
    std::vector<std::string> args(argv + 1, argv + argc);
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& s = args[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= args.size()) {
                std::cerr << "error: " << s << " needs a value\n";
                std::exit(1);
            }
            return args[++i];
        };
        if (s == "--version") a.mode = "version";
        else if (s == "--probe") a.mode = "probe", a.url = next();
        else if (s == "--record") a.mode = "record", a.url = next();
        else if (s == "--dump-events") a.mode = "dump", a.url = next();
        else if (s == "--json") a.json = true;
        else if (s == "--ndi-list") a.mode = "ndi-list";
        else if (s == "--ndi-wait") a.ndiWait = std::atof(next().c_str());
        else if (s == "--ndi-extra-ips") a.ndiExtraIps = next();
        else if (s == "--out") a.outDir = next();
        else if (s == "--file") a.fileName = next();
        else if (s == "--duration") a.duration = std::atof(next().c_str());
        else if (s == "--timeout") a.timeout = std::atof(next().c_str());
        else if (s == "--split-bytes") a.splitBytes = std::strtoull(next().c_str(), nullptr, 10);
        else if (s == "--no-preroll") a.noPreroll = true;
        else if (s == "--fast") a.fast = true;
        else if (s == "--no-hwaccel") a.hwaccel = false;
        else if (s == "--no-video") a.video = false;
        else if (s == "--no-audio") a.audio = false;
        else if (s == "--verbose") a.verbose = true;
        else if (s == "--preroll") a.preroll = std::atof(next().c_str());
        else if (s == "--opt") {
            const std::string kv = next();
            const auto eq = kv.find('=');
            if (eq == std::string::npos) {
                std::cerr << "error: --opt expects key=value\n";
                return 1;
            }
            a.avopts[kv.substr(0, eq)] = kv.substr(eq + 1);
        } else if (s == "-h" || s == "--help") {
            usage();
            return 0;
        } else {
            std::cerr << "error: unknown argument " << s << "\n";
            usage();
            return 1;
        }
    }
    av_log_set_level(a.verbose ? AV_LOG_INFO : AV_LOG_FATAL);
    if (a.mode == "version") {
        std::cout << "strata-cli " << LP_VERSION_STRING << "\n" << lp::ffmpegVersionInfo() << "\n";
        std::cout << "NDI: " << (lp::ndiAvailable() ? lp::ndiStatus() : "unavailable (" + lp::ndiStatus() + ")") << "\n";
        return 0;
    }
    if (a.mode == "probe") return cmdProbe(a);
    if (a.mode == "ndi-list") return cmdNdiList(a);
    if (a.mode == "record") return cmdRecord(a);
    if (a.mode == "dump") return cmdDumpEvents(a);
    usage();
    return 1;
}
