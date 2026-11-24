#pragma once
// The playback + analysis pipeline. No Qt dependency: the GUI and the headless CLI both drive it.
//
// Threads (owned internally):
//   input   : opens source; for byte-stream TS protocols (udp, srt, rist, tcp, file .ts/.m2ts, rtp
//             carrying TS) it opens the protocol with avio and wraps it in a custom AVIOContext whose
//             read callback TEES the exact received bytes to (a) the raw recorder and (b) TsAnalyzer,
//             then demuxes with avformat. RTP: strip the RTP header before teeing/demuxing TS.
//             Other inputs (rtmp, hls, rtsp, mp4/mov/mxf/mkv files) demux directly; recording then
//             uses remux-copy (no re-encode) into .ts (or .mkv if codecs don't fit TS).
//   video   : decode (hwaccel: videotoolbox/vaapi/d3d11va/cuda when enabled, fallback sw), extract
//             ancillary side data (A53 CC -> cc_dec, S12M timecode, HDR, AFD), convert to RGBA +
//             downscaled YUV444 scope image, queue for presentation.
//   audio   : decode, swresample to interleaved float at source rate (stereo downmix optional),
//             feed AudioMeter and IAudioOutput.
//   present : pops video frames at their pts against the master clock (audio clock if audio is
//             playing, else system clock), drops late frames, calls listener->onVideoFrame.
// Callbacks are invoked on these internal threads; listeners must be thread-safe.
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include "../analysis/AudioMeter.h"
#include "../analysis/Events.h"
#include "../analysis/MediaInfo.h"
#include "../analysis/TsAnalyzer.h"
#include "AudioOutput.h"
#include "SharedClock.h"
#include "Frames.h"

namespace lp {

enum class PlayerState { Idle, Opening, Playing, Paused, Buffering, Ended, Error };
const char* toString(PlayerState s);

struct OpenOptions {
    std::string url;                 // file path, file://, udp://, srt://, rist://, rtp://, tcp://, rtmp://, http(s)://...m3u8, rtsp://, ndi://<source name>
    bool hwaccel = true;
    bool realtime = true;            // false: decode files as fast as possible (headless analysis/tests)
    bool decodeVideo = true;         // false: demux + analyze only (fast probe of events)
    bool decodeAudio = true;
    bool convertRgba = true;         // false: skip RGBA conversion (headless)
    // Deinterlace the RGBA picture with libavfilter bwdif (one output frame per input frame):
    // -1 auto = only frames flagged interlaced, 0 off, 1 force every frame. Needs convertRgba; the
    // scope image (VideoFrame::scope) and all metadata always come from the original decoded frame.
    int deinterlace = -1;
    // Multiviewer: present against a clock shared with other Players (frame pts == clock + offset)
    // instead of this Player's own audio/system clock. Live sources normally stay unsynced.
    std::shared_ptr<SharedClock> sharedClock;
    double clockOffsetSec = 0;
    bool audioEnabled = true;        // false: decode audio (meters, onAudio) but don't open the device
    bool computeScope = true;        // false: skip VideoFrame::scope (saves a scale per frame)
    int maxOutputWidth = 0;          // >0: RGBA downscaled to at most this width (aspect kept)
    int decoderThreads = 0;          // 0 = auto (all cores); multiviewer tiles cap it so one software
                                     // decode can't starve the other tiles
    double prerollSeconds = 60.0;    // raw recorder ring buffer length (0 disables)
    double openTimeoutSec = 10.0;
    // Live network sources: when the input ends or errors, emit Warning "input lost, reconnecting",
    // go to Buffering and reopen every reconnectDelaySec until it works (or close()), then emit Info
    // "reconnected". A raw recording keeps appending to the same file across the gap. UDP/RTP never
    // "end": a data stall > 2 s emits the same pair of events when the data stops and resumes.
    bool autoReconnect = true;
    double reconnectDelaySec = 2.0;
    std::map<std::string, std::string> avOptions; // passed to avformat_open_input / protocol
};

struct RecordOptions {
    std::string directory;           // output dir; file name auto: <proto>_<host>_<YYYYmmdd-HHMMSS>.<ext>
    std::string fileName;            // optional explicit file name (overrides auto)
    uint64_t splitBytes = 0;         // 0 = no split; else start new file (suffix _001, _002...) at this size
    bool includePreroll = true;      // prepend the pre-roll ring buffer
};

struct RecordingStatus {
    bool active = false;
    bool rawMode = false;            // true = byte-exact dump, false = remux-copy
    std::string currentFile;
    uint64_t bytesWritten = 0;       // total across splits
    double seconds = 0;
    int fileCount = 0;
    uint64_t droppedBytes = 0;       // data lost because the disk could not keep up (writer backlog full)
    uint64_t droppedPackets = 0;     // ... as whole TS packets (raw) / AVPackets (remux)
};

struct PlayerStats {
    double inputBitrateBps = 0;      // last ~1 s
    uint64_t bytesRead = 0;
    uint64_t videoFramesDecoded = 0, videoFramesPresented = 0, videoFramesDropped = 0;
    uint64_t audioFramesDecoded = 0;
    uint64_t decodeErrors = 0;
    double avSyncMs = 0;             // video pts - master clock at presentation
    double videoQueueSec = 0, audioBufferedSec = 0;
    std::string hwaccel;             // "videotoolbox", "none", ...
    double position = NAN;           // current presentation pts (seconds)
    double wallclock = 0;            // seconds since open
};

class IPlayerListener {
public:
    virtual ~IPlayerListener() = default;
    virtual void onState(PlayerState state, const std::string& message) {}
    virtual void onInfo(const MediaInfo& info) {}                          // after open + on stream change
    virtual void onVideoFrame(std::shared_ptr<const VideoFrame> frame) {}   // at presentation time
    virtual void onAudio(std::shared_ptr<const AudioBlock> block) {}       // at decode time
    virtual void onEvent(const AnalysisEvent& ev) {}
    virtual void onPacket(const PacketStat& p) {}                          // every demuxed packet
};

class Player {
public:
    Player(IPlayerListener* listener, std::unique_ptr<IAudioOutput> audio);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    bool open(const OpenOptions& opts);      // async: returns after threads start; state via onState
    void close();                            // stops everything, joins threads (idempotent)
    void setPaused(bool paused);
    bool seek(double seconds);               // files only
    // Show the next (+1) or previous (-1) frame and stay paused (pauses first if playing). Files with
    // video only; false for live sources, nothing open or no video. Back-steps seek to the keyframe
    // at/before the target and decode forward to it (repeated presses accumulate).
    bool stepFrame(int dir);
    double frameDuration() const;            // seconds per frame of the presented video (0.04 default)
    void setVolume(float v);
    void setDeinterlace(int mode);
    // Multiviewer controls (thread-safe, take effect immediately):
    void setSharedClock(std::shared_ptr<SharedClock> clock); // nullptr = own clock again
    void setClockOffset(double sec);
    void setAudioEnabled(bool enabled);      // the audible tile drives the shared clock
    void setMaxOutputWidth(int px);
    bool seekPts(double streamPts);          // seek to an absolute stream pts (files only)
    double startTime() const;                // first video pts (else container start), NaN before open           // -1 auto, 0 off, 1 force; applies from the next frame

    bool startRecording(const RecordOptions& opts, std::string* error = nullptr);
    void stopRecording();
    RecordingStatus recordingStatus() const;

    PlayerState state() const;
    MediaInfo info() const;
    PlayerStats stats() const;
    TsSnapshot tsSnapshot() const;           // empty if source is not TS
    bool isTsSource() const;
    MeterSnapshot audioMeters() const;
    void resetLoudness();                    // restart integrated loudness / LRA / true-peak max
    double duration() const;                 // NaN for live
    bool isLive() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Synchronous probe (open, find_stream_info, close). Used by --probe and the Inspector for files.
bool probe(const std::string& url, MediaInfo& out, std::string* error = nullptr, double timeoutSec = 10.0);

// Library versions / build configuration string for the About box and reports.
std::string ffmpegVersionInfo();

// URL with credentials masked, for window titles, logs, reports and events:
// user:pass@ -> user:***@, sensitive query values (passphrase, streamid, key, token, password, auth,
// secret, sig...) -> ***, and the RTMP stream key (path after the application name) -> ***.
// Everything lp:: emits (error events, MediaInfo::container.url) is already redacted.
std::string redactUrl(const std::string& url);

} // namespace lp
