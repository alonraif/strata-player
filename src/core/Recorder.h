#pragma once
// Raw byte-exact TS recorder (with pre-roll ring buffer), remux-copy recorder and encode recorder
// (uncompressed sources such as NDI: FFV1 + PCM in Matroska). Private to lpcore.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../analysis/Events.h"
#include "FFUtil.h"
#include "Player.h"

namespace lp::detail {

using EventSink = std::function<void(AnalysisEvent)>;

// "<proto>_<host-or-basename>_<YYYYmmdd-HHMMSS>" (no extension)
std::string autoRecordingBaseName(const std::string& scheme, const std::string& host);

// Builds the output path of split part `part` (0 = no split: "<base>.ext"; 1.. = "<base>_001.ext").
std::string recordingPartPath(const std::string& dir, const std::string& baseName, const std::string& ext, int part);

class RawRecorder {
public:
    RawRecorder();
    ~RawRecorder();
    void setPreroll(double seconds);
    void setEventSink(EventSink sink, std::function<double()> wallclock);
    // Input thread: every received byte. Never blocks on disk.
    void feed(const uint8_t* data, size_t len);
    // fileBase: path without extension or explicit file name (with extension).
    bool start(const RecordOptions& opts, const std::string& autoBase, std::string* error);
    void stop();
    RecordingStatus status() const;
    bool active() const { return active_.load(); }

private:
    struct Chunk {
        double t = 0;
        bool sealed = false; // handed to the writer: never append again
        std::shared_ptr<std::vector<uint8_t>> data;
    };
    void writerLoop();
    void writeAligned(const uint8_t* p, size_t n);
    void writeSplit(const uint8_t* p, size_t n);
    bool openPart(std::string* error);
    void emit(const std::string& title, const nlohmann::json& data, EventType type = EventType::Recording);

    mutable std::mutex ringMutex_;
    std::deque<Chunk> ring_;
    size_t ringBytes_ = 0;
    double prerollSec_ = 60;

    std::atomic<bool> active_{false};
    std::mutex qMutex_;
    std::condition_variable qCv_;
    struct QItem {
        std::shared_ptr<std::vector<uint8_t>> data;
        bool preroll = false; // pre-roll chunks don't count against the live backlog cap
    };
    void queueLive(const uint8_t* data, size_t len, double now, bool& warn);
    size_t findSync(const uint8_t* p, size_t n) const;
    std::deque<QItem> queue_;
    size_t liveQueueBytes_ = 0;
    bool stopReq_ = false;
    bool dropping_ = false;
    std::atomic<uint64_t> droppedBytes_{0};
    double lastDropWarn_ = 0;
    std::atomic<int> stride_{188};    // detected TS packet size (188/192/204)
    std::thread writer_;

    // writer-thread state
    std::ofstream file_;
    bool aligned_ = false;
    std::vector<uint8_t> alignBuf_;
    uint64_t fileBytes_ = 0;
    int part_ = 0;
    RecordOptions opts_;
    std::string base_, ext_;

    mutable std::mutex statusMutex_;
    RecordingStatus status_;
    double startTime_ = 0;
    EventSink sink_;
    std::function<double()> wallclock_;
};

class RemuxRecorder {
public:
    RemuxRecorder();
    ~RemuxRecorder();
    void setEventSink(EventSink sink, std::function<double()> wallclock);
    bool start(const RecordOptions& opts, const std::string& autoBase, std::string* error);
    // Input thread: every demuxed packet. Starts writing at the next video keyframe (or any packet if
    // no keyframe arrives within 5 s).
    void push(AVFormatContext* fmt, const AVPacket* pkt);
    // Stream layout changed / input reconnected: re-initialise into a new part at the next keyframe.
    void restartAtNextKeyframe();
    void stop();
    RecordingStatus status() const;
    bool active() const { return active_.load(); }

private:
    struct StreamDesc {
        int inIndex = -1;
        AVCodecParameters* par = nullptr;
        AVRational tb{1, 90000};
    };
    struct Item {
        AVPacket* pkt = nullptr;
        std::vector<StreamDesc> init; // non-empty => (re)initialize output
        int64_t startUs = 0;
    };
    void writerLoop();
    bool openOutput(std::string* error);
    void closeOutput();
    void emit(const std::string& title, const nlohmann::json& data, EventType type = EventType::Recording);

    std::atomic<bool> active_{false};
    std::mutex pushMutex_;            // serializes push() (input thread) against start()/stop()
    bool started_ = false;            // input thread: init item sent
    double armTime_ = 0;
    std::atomic<uint64_t> droppedPkts_{0}, droppedBytes_{0};
    double lastDropWarn_ = 0;
    std::vector<int> map_;            // input stream index -> output index (-1 skip)
    int videoIn_ = -1;
    std::mutex qMutex_;
    std::condition_variable qCv_;
    std::deque<Item> queue_;
    size_t queueBytes_ = 0;
    bool stopReq_ = false;
    std::thread writer_;

    // writer-thread state
    AVFormatContext* out_ = nullptr;
    std::vector<StreamDesc> streams_;
    int64_t startUs_ = 0;
    int part_ = 0;
    std::string base_, ext_;
    RecordOptions opts_;
    uint64_t closedBytes_ = 0;
    int partsOpened_ = 0;
    bool waitKey_ = false;            // after a timestamp discontinuity: drop until the next keyframe
    std::vector<int64_t> lastDts_;    // per output stream, output time base
    bool restartPart(const std::string& why); // close the current part, continue in a new one

    mutable std::mutex statusMutex_;
    RecordingStatus status_;
    double startTime_ = 0;
    EventSink sink_;
    std::function<double()> wallclock_;
};


// Encodes decoded frames (sources without a compressed stream, e.g. NDI) into Matroska: FFV1 video
// (lossless, built into FFmpeg) + PCM float audio. Frames are queued (bounded) and encoded on a
// writer thread; when the backlog is full whole frames are dropped and reported.
class EncodeRecorder {
public:
    EncodeRecorder();
    ~EncodeRecorder();
    void setEventSink(EventSink sink, std::function<double()> wallclock);
    // expectVideo: wait for the first video frame before writing (audio before it is dropped).
    // audioRate/audioChannels: audio stream to include (0 = none; audio appearing later or a format
    // change starts a new part).
    bool start(const RecordOptions& opts, const std::string& autoBase, bool expectVideo, int audioRate, int audioChannels,
               std::string* error);
    // Any thread. pts in seconds; the frame is referenced, not copied.
    void pushVideo(const AVFrame* f, double pts, AVRational frameRate);
    void pushAudio(const AVFrame* f, double pts); // AV_SAMPLE_FMT_FLTP
    void stop();
    RecordingStatus status() const;
    bool active() const { return active_.load(); }

private:
    struct Item {
        AVFrame* frame = nullptr;
        bool video = false;
        double pts = NAN;
        AVRational rate{0, 1};
        size_t bytes = 0;
    };
    void writerLoop();
    void process(Item& it);
    void push(const AVFrame* f, bool video, double pts, AVRational rate);
    bool openOutput(const Item& first, std::string* error);
    void closeOutput();
    bool restartPart(const Item& it, const std::string& why);
    void encodeVideo(const Item& it);
    void encodeAudio(const Item& it);
    bool writePackets(AVCodecContext* enc, AVStream* st);
    void emit(const std::string& title, const nlohmann::json& data, EventType type = EventType::Recording);

    std::atomic<bool> active_{false};
    std::mutex qMutex_;
    std::condition_variable qCv_;
    std::deque<Item> queue_;
    size_t queueBytes_ = 0;
    bool stopReq_ = false;
    std::thread writer_;
    std::atomic<uint64_t> droppedFrames_{0}, droppedBytes_{0};
    double lastDropWarn_ = 0;

    // writer-thread state
    RecordOptions opts_;
    std::string base_, ext_;
    bool expectVideo_ = true;
    int wantRate_ = 0, wantChannels_ = 0;   // audio stream of the next part
    AVFormatContext* out_ = nullptr;
    AVCodecContext* venc_ = nullptr;
    AVCodecContext* aenc_ = nullptr;
    AVStream* vst_ = nullptr;
    AVStream* ast_ = nullptr;
    SwsContext* sws_ = nullptr;
    AVFrame* vconv_ = nullptr;
    int vW_ = 0, vH_ = 0, vInFmt_ = -1;
    double startPts_ = NAN;
    int64_t lastVPts_ = INT64_MIN;
    int64_t nextASample_ = INT64_MIN;
    double lastPtsSeen_ = NAN;
    int part_ = 0;
    int partsOpened_ = 0;
    uint64_t closedBytes_ = 0;

    mutable std::mutex statusMutex_;
    RecordingStatus status_;
    double startTime_ = 0;
    EventSink sink_;
    std::function<double()> wallclock_;
};

} // namespace lp::detail
