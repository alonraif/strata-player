// NDI receive tests: an in-process NDI test sender (tests/tools/NdiTestSender.h) is discovered,
// played, recorded, paused, interrupted and closed. Skipped when the NDI runtime can't be loaded;
// without the NDI SDK only the "unavailable" contract is checked.
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>
#include "NdiLib.h"
#include "Player.h"
#if defined(LP_HAVE_NDI)
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include "NdiTestSender.h"
#endif

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

class NdiCollector : public lp::IPlayerListener {
public:
    void onState(lp::PlayerState s, const std::string& m) override {
        std::lock_guard<std::mutex> lk(mu);
        state = s;
        if (s == lp::PlayerState::Error) error = m;
    }
    void onInfo(const lp::MediaInfo& i) override {
        std::lock_guard<std::mutex> lk(mu);
        info = i;
        ++infoCount;
    }
    void onVideoFrame(std::shared_ptr<const lp::VideoFrame> f) override {
        std::lock_guard<std::mutex> lk(mu);
        last = f;
        ++videoFrames;
    }
    void onAudio(std::shared_ptr<const lp::AudioBlock> b) override {
        std::lock_guard<std::mutex> lk(mu);
        lastAudio = b;
        ++audioBlocks;
    }
    void onEvent(const lp::AnalysisEvent& e) override {
        std::lock_guard<std::mutex> lk(mu);
        events.push_back(e);
    }
    lp::PlayerState getState() {
        std::lock_guard<std::mutex> lk(mu);
        return state;
    }
    bool waitState(lp::PlayerState s, double sec) {
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(sec)) {
            if (getState() == s) return true;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }
    bool waitEvent(const std::string& title, double sec) {
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(sec)) {
            {
                std::lock_guard<std::mutex> lk(mu);
                for (auto& e : events)
                    if (e.title.find(title) != std::string::npos) return true;
            }
            std::this_thread::sleep_for(20ms);
        }
        return false;
    }
    uint64_t frames() {
        std::lock_guard<std::mutex> lk(mu);
        return videoFrames;
    }

    std::mutex mu;
    lp::PlayerState state = lp::PlayerState::Idle;
    std::string error;
    lp::MediaInfo info;
    std::shared_ptr<const lp::VideoFrame> last;
    std::shared_ptr<const lp::AudioBlock> lastAudio;
    uint64_t videoFrames = 0, audioBlocks = 0, infoCount = 0;
    std::vector<lp::AnalysisEvent> events;
};

} // namespace

#if defined(LP_HAVE_NDI)

namespace {

const lp::StreamInfo* findStream(const lp::MediaInfo& mi, const std::string& type) {
    for (auto& s : mi.streams)
        if (s.mediaType == type) return &s;
    return nullptr;
}

std::string uniqueName() { return "STRATA-GTEST-" + std::to_string((long)getpid()); }

// Starts the sender and resolves its full network name ("HOST (STRATA-GTEST-pid)").
bool startAndDiscover(lp::test::NdiTestSender& snd, const std::string& name, std::string& full, bool stampTc = true,
                      bool fields = false) {
    lp::test::NdiTestSender::Options o;
    o.name = name;
    o.videoTc = o.audioTc = stampTc;
    if (fields) o.width = 1920, o.height = 1080, o.fpsN = 30000, o.fpsD = 1001, o.fields = true;
    if (!snd.start(o)) return false;
    lp::NdiDiscovery disc;
    if (!disc.start()) return false;
    std::vector<lp::NdiSourceInfo> list;
    disc.waitFor("(" + name + ")", 15, &list);
    for (auto& s : list)
        if (s.name.find("(" + name + ")") != std::string::npos) full = s.name;
    return !full.empty();
}

} // namespace

TEST(CoreNdi, DiscoverPlayRecordPauseStallClose) {
    if (!lp::ndiAvailable()) GTEST_SKIP() << "NDI runtime unavailable: " << lp::ndiStatus();
    const std::string name = uniqueName();
    std::string full;
    auto snd = std::make_unique<lp::test::NdiTestSender>();
    ASSERT_TRUE(startAndDiscover(*snd, name, full)) << "test sender not discovered";

    // probe
    lp::MediaInfo pi;
    std::string perr;
    ASSERT_TRUE(lp::probe("ndi://" + full, pi, &perr, 10)) << perr;
    ASSERT_NE(findStream(pi, "video"), nullptr);
    EXPECT_EQ(findStream(pi, "video")->width, 1280);

    NdiCollector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = "ndi://" + full;
    o.openTimeoutSec = 10;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitState(lp::PlayerState::Playing, 12)) << c.error;
    EXPECT_TRUE(p.isLive());
    EXPECT_TRUE(std::isnan(p.duration()));
    // wait for ~1.2 s worth of frames + audio (bounded: slow CI VMs present late)
    for (int i = 0; i < 400; ++i) {
        {
            std::lock_guard<std::mutex> lk(c.mu);
            if (c.videoFrames > 30 && c.audioBlocks > 30) break;
        }
        std::this_thread::sleep_for(20ms);
    }

    {
        std::lock_guard<std::mutex> lk(c.mu);
        EXPECT_GT(c.videoFrames, 30u);
        EXPECT_GT(c.audioBlocks, 30u);
        EXPECT_EQ(c.info.container.formatName, "NDI");
        const lp::StreamInfo* v = findStream(c.info, "video");
        const lp::StreamInfo* a = findStream(c.info, "audio");
        ASSERT_NE(v, nullptr);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(v->width, 1280);
        EXPECT_EQ(v->height, 720);
        EXPECT_NEAR(v->avgFrameRate, 25.0, 0.01);
        EXPECT_EQ(v->codecTag, "UYVY");
        EXPECT_EQ(v->fieldOrder, "progressive");
        EXPECT_EQ(a->channels, 2);
        EXPECT_EQ(a->sampleRate, 48000);
        ASSERT_TRUE(c.last);
        EXPECT_EQ(c.last->width, 1280);
        EXPECT_EQ(c.last->height, 720);
        EXPECT_EQ(c.last->rgba.size(), 1280u * 720u * 4u);
        EXPECT_FALSE(c.last->timecode.empty());
        EXPECT_TRUE(c.last->scope != nullptr);
        // left bar is 75% grey (Y 180 limited range -> ~191 full range)
        const uint8_t* px = c.last->rgba.data() + (size_t)(100 * 1280 + 20) * 4;
        EXPECT_NEAR(px[0], 191, 6);
        EXPECT_NEAR(px[1], 191, 6);
        EXPECT_NEAR(px[2], 191, 6);
        ASSERT_TRUE(c.lastAudio);
        EXPECT_EQ(c.lastAudio->channels, 2);
    }
    const lp::MeterSnapshot m = p.audioMeters();
    ASSERT_EQ(m.channels, 2);
    EXPECT_NEAR(m.peakDb[0], -20.0, 1.0); // 0.1 amplitude tone

    // recording: FFV1 + PCM in Matroska
    const fs::path dir = fs::temp_directory_path() / ("lp_ndi_rec_" + std::to_string((long)getpid()));
    fs::remove_all(dir);
    lp::RecordOptions ro;
    ro.directory = dir.string();
    ro.fileName = "ndi.mkv";
    std::string rerr;
    ASSERT_TRUE(p.startRecording(ro, &rerr)) << rerr;
    std::this_thread::sleep_for(2500ms);
    p.stopRecording();
    const lp::RecordingStatus rs = p.recordingStatus();
    EXPECT_FALSE(rs.rawMode);
    EXPECT_EQ(rs.fileCount, 1);
    EXPECT_GT(rs.bytesWritten, 100000u);
    lp::MediaInfo ri;
    ASSERT_TRUE(lp::probe(rs.currentFile, ri, &rerr)) << rerr;
    ASSERT_NE(findStream(ri, "video"), nullptr);
    ASSERT_NE(findStream(ri, "audio"), nullptr);
    EXPECT_EQ(findStream(ri, "video")->codecName, "ffv1");
    EXPECT_EQ(findStream(ri, "video")->width, 1280);
    EXPECT_EQ(findStream(ri, "audio")->codecName, "pcm_f32le");
    EXPECT_EQ(findStream(ri, "audio")->channels, 2);
    EXPECT_GT(ri.container.duration, 1.5);
    fs::remove_all(dir);

    // live pause: frames stop, resume continues from the live edge
    p.setPaused(true);
    EXPECT_EQ(p.state(), lp::PlayerState::Paused);
    std::this_thread::sleep_for(300ms);
    const uint64_t atPause = c.frames();
    std::this_thread::sleep_for(700ms);
    EXPECT_LE(c.frames(), atPause + 1);
    p.setPaused(false);
    EXPECT_EQ(p.state(), lp::PlayerState::Playing);
    // frames resume (bounded wait: slow CI VMs deliver well under the nominal rate)
    for (int i = 0; i < 100 && c.frames() <= atPause + 15; ++i) std::this_thread::sleep_for(50ms);
    EXPECT_GT(c.frames(), atPause + 15);

    // sender goes away: Buffering + "input lost", comes back: "reconnected" + Playing
    snd.reset();
    EXPECT_TRUE(c.waitEvent("input lost, reconnecting", 6));
    EXPECT_TRUE(c.waitState(lp::PlayerState::Buffering, 1));
    snd = std::make_unique<lp::test::NdiTestSender>();
    lp::test::NdiTestSender::Options so;
    so.name = name;
    ASSERT_TRUE(snd->start(so));
    EXPECT_TRUE(c.waitEvent("reconnected", 15));
    EXPECT_TRUE(c.waitState(lp::PlayerState::Playing, 2));

    const auto t0 = std::chrono::steady_clock::now();
    p.close();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
    EXPECT_EQ(p.state(), lp::PlayerState::Idle);
}

TEST(CoreNdi, TimecodeStampedAndMissing) {
    if (!lp::ndiAvailable()) GTEST_SKIP() << "NDI runtime unavailable: " << lp::ndiStatus();
    for (const bool stamp : {true, false}) {
        SCOPED_TRACE(stamp ? "stamped" : "missing");
        const std::string name = uniqueName() + (stamp ? "-TC" : "-NOTC");
        std::string full;
        lp::test::NdiTestSender snd;
        ASSERT_TRUE(startAndDiscover(snd, name, full, stamp)) << "test sender not discovered";
        NdiCollector c;
        lp::Player p(&c, nullptr);
        lp::OpenOptions o;
        o.url = "ndi://" + full;
        o.convertRgba = false;
        ASSERT_TRUE(p.open(o));
        ASSERT_TRUE(c.waitState(lp::PlayerState::Playing, 10));
        // wait until frames carry the audio state too
        std::shared_ptr<const lp::VideoFrame> f;
        for (int i = 0; i < 300; ++i) {
            {
                std::lock_guard<std::mutex> lk(c.mu);
                f = c.last;
            }
            if (f && f->audioTcStamped >= 0) break;
            std::this_thread::sleep_for(20ms);
        }
        ASSERT_TRUE(f);
        EXPECT_EQ(f->videoTcStamped, stamp ? 1 : 0);
        EXPECT_EQ(f->audioTcStamped, stamp ? 1 : 0);
        if (stamp) {
            EXPECT_EQ(f->timecode.size(), 11u) << f->timecode;
            EXPECT_EQ(f->audioTimecode.size(), 11u) << f->audioTimecode;
            EXPECT_FALSE(c.waitEvent("timecode missing", 0.5));
        } else {
            EXPECT_TRUE(f->timecode.empty()) << f->timecode;
            EXPECT_TRUE(c.waitEvent("NDI video timecode missing", 3));
            EXPECT_TRUE(c.waitEvent("NDI audio timecode missing", 3));
        }
        p.close();
    }
}

// Interlaced sources send field_0 / field_1 frames: the stream description must stay stable (no
// MediaInfo update per field, which made the Inspector flicker), and frames come out woven 1080i.
TEST(CoreNdi, FieldSourceIsStable) {
    if (!lp::ndiAvailable()) GTEST_SKIP() << "NDI runtime unavailable: " << lp::ndiStatus();
    const std::string name = uniqueName() + "-1080I";
    std::string full;
    lp::test::NdiTestSender snd;
    ASSERT_TRUE(startAndDiscover(snd, name, full, true, true)) << "test sender not discovered";
    NdiCollector c;
    lp::Player p(&c, nullptr);
    lp::OpenOptions o;
    o.url = "ndi://" + full;
    o.convertRgba = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitState(lp::PlayerState::Playing, 10));
    std::this_thread::sleep_for(1500ms);   // let video + audio descriptions settle
    uint64_t before, framesBefore;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        before = c.infoCount;
        framesBefore = c.videoFrames;
    }
    // keep receiving until 30 frames (1 s at 29.97 fps) arrived, up to 6 s on slow CI VMs
    for (int i = 0; i < 120; ++i) {
        std::this_thread::sleep_for(50ms);
        std::lock_guard<std::mutex> lk(c.mu);
        if (i >= 40 && c.videoFrames - framesBefore > 30u) break;   // and at least 2 s
    }
    std::lock_guard<std::mutex> lk(c.mu);
    EXPECT_LE(c.infoCount - before, 1u) << "MediaInfo re-sent while the source did not change";
    EXPECT_GT(c.videoFrames - framesBefore, 30u);
    ASSERT_TRUE(c.last);
    EXPECT_EQ(c.last->codedHeight, 1080);
    EXPECT_TRUE(c.last->interlaced);
    const lp::StreamInfo* v = findStream(c.info, "video");
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(v->height, 1080);
    EXPECT_EQ(v->metadata.at("ndi_frame_format"), "fields");
}

TEST(CoreNdi, MissingSourceTimesOut) {
    if (!lp::ndiAvailable()) GTEST_SKIP() << "NDI runtime unavailable: " << lp::ndiStatus();
    NdiCollector c;
    lp::Player p(&c, nullptr);
    lp::OpenOptions o;
    o.url = "ndi://NO-SUCH-HOST (No Such Source)";
    o.openTimeoutSec = 1.5;
    ASSERT_TRUE(p.open(o));
    EXPECT_TRUE(c.waitState(lp::PlayerState::Error, 5));
    EXPECT_NE(c.error.find("not found"), std::string::npos) << c.error;
    p.close();
    lp::MediaInfo mi;
    std::string err;
    EXPECT_FALSE(lp::probe(o.url, mi, &err, 1.0));
    EXPECT_FALSE(err.empty());
}

#else

TEST(CoreNdi, UnavailableWithoutSdk) {
    EXPECT_FALSE(lp::ndiBuiltIn());
    EXPECT_FALSE(lp::ndiAvailable());
    EXPECT_EQ(lp::ndiStatus(), "built without NDI support");
    lp::NdiDiscovery d;
    EXPECT_FALSE(d.start());
    EXPECT_TRUE(d.sources().empty());
    lp::MediaInfo mi;
    std::string err;
    EXPECT_FALSE(lp::probe("ndi://MY-PC (Source 1)", mi, &err, 1.0));
    EXPECT_NE(err.find("NDI support not built"), std::string::npos);
}

#endif
