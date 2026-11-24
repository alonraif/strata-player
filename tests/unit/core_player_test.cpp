// Core pipeline tests: probe, headless playback, recording, timecode, lifecycle.
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>
#include "Player.h"
#include "core_test_media.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

class Collector : public lp::IPlayerListener {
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
        frames.push_back(f);
        if (frames.size() > 400) frames.erase(frames.begin()); // bound memory
        ++videoFrames;
    }
    void onAudio(std::shared_ptr<const lp::AudioBlock> b) override {
        std::lock_guard<std::mutex> lk(mu);
        ++audioBlocks;
        lastAudio = b;
    }
    void onEvent(const lp::AnalysisEvent& e) override {
        std::lock_guard<std::mutex> lk(mu);
        events.push_back(e);
    }
    void onPacket(const lp::PacketStat&) override { ++packets; }

    lp::PlayerState getState() {
        std::lock_guard<std::mutex> lk(mu);
        return state;
    }
    bool waitFor(lp::PlayerState s, double sec) {
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(sec)) {
            const auto st = getState();
            if (st == s) return true;
            if (st == lp::PlayerState::Error && s != lp::PlayerState::Error) return false;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }

    std::mutex mu;
    lp::PlayerState state = lp::PlayerState::Idle;
    std::string error;
    lp::MediaInfo info;
    int infoCount = 0;
    std::vector<std::shared_ptr<const lp::VideoFrame>> frames;
    uint64_t videoFrames = 0, audioBlocks = 0;
    std::shared_ptr<const lp::AudioBlock> lastAudio;
    std::vector<lp::AnalysisEvent> events;
    std::atomic<uint64_t> packets{0};
};

std::vector<char> readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

class CoreMedia : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        av_log_set_level(AV_LOG_ERROR);
        dir = lptest::tempDir();
        fs::create_directories(dir); // may have been removed by a previous suite's teardown
        lptest::MediaSpec ts;
        ts.path = (dir / "mpeg2_tc.ts").string();
        ts.timecode = "10:00:00:00";
        ts.seconds = 2.0;
        ASSERT_EQ(lptest::makeMedia(ts), "");
        lptest::MediaSpec mov;
        mov.path = (dir / "tc.mov").string();
        mov.timecode = "01:02:03:04";
        mov.audioChannels = 0;
        mov.seconds = 1.0;
        ASSERT_EQ(lptest::makeMedia(mov), "");
        lptest::MediaSpec mkv;
        mkv.path = (dir / "six.mkv").string();
        mkv.audioChannels = 6;
        mkv.audioCodec = "aac";
        mkv.width = 640;
        mkv.height = 360;
        mkv.fps = AVRational{30000, 1001};
        mkv.seconds = 1.5;
        ASSERT_EQ(lptest::makeMedia(mkv), "");
    }
    static void TearDownTestSuite() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    static inline fs::path dir;
};

} // namespace

TEST_F(CoreMedia, ProbeMpegTs) {
    lp::MediaInfo mi;
    std::string err;
    ASSERT_TRUE(lp::probe((dir / "mpeg2_tc.ts").string(), mi, &err)) << err;
    EXPECT_EQ(mi.container.formatName, "mpegts");
    EXPECT_FALSE(mi.container.isLive);
    EXPECT_NEAR(mi.container.duration, 2.0, 0.2);
    ASSERT_EQ(mi.container.programs.size(), 1u);
    EXPECT_EQ(mi.container.programs[0].pmtPid, 4096);
    EXPECT_EQ(mi.container.programs[0].pcrPid, 256);
    ASSERT_EQ(mi.streams.size(), 2u);
    const lp::StreamInfo& v = mi.streams[0];
    EXPECT_EQ(v.mediaType, "video");
    EXPECT_EQ(v.codecName, "mpeg2video");
    EXPECT_EQ(v.id, 256);
    EXPECT_EQ(v.width, 1280);
    EXPECT_EQ(v.height, 720);
    EXPECT_NEAR(v.avgFrameRate, 25.0, 0.01);
    EXPECT_EQ(v.frameRateText, "25 (25/1)");
    EXPECT_EQ(v.chroma, "4:2:0");
    EXPECT_EQ(v.bitDepth, 8);
    EXPECT_EQ(v.pixFmt, "yuv420p");
    EXPECT_EQ(v.colorPrimaries, "bt709");
    EXPECT_EQ(v.colorTransfer, "bt709");
    EXPECT_EQ(v.colorSpace, "bt709");
    EXPECT_EQ(v.colorRange, "tv");
    EXPECT_EQ(v.hdrFormat, "SDR");
    EXPECT_EQ(v.dar, "16:9");
    const lp::StreamInfo& a = mi.streams[1];
    EXPECT_EQ(a.mediaType, "audio");
    EXPECT_EQ(a.codecName, "mp2");
    EXPECT_EQ(a.sampleRate, 48000);
    EXPECT_EQ(a.channels, 2);
    EXPECT_EQ(a.channelLayout, "stereo");
}

TEST_F(CoreMedia, ProbeMkvSurroundAndNtscRate) {
    lp::MediaInfo mi;
    std::string err;
    ASSERT_TRUE(lp::probe((dir / "six.mkv").string(), mi, &err)) << err;
    EXPECT_EQ(mi.container.formatName.rfind("matroska", 0), 0u);
    ASSERT_EQ(mi.streams.size(), 2u);
    EXPECT_EQ(mi.streams[0].frameRateText, "29.97 (30000/1001)");
    EXPECT_EQ(mi.streams[1].channels, 6);
    EXPECT_EQ(mi.streams[1].channelLayout, "5.1");
    EXPECT_EQ(mi.streams[1].codecName, "aac");
    EXPECT_EQ(mi.streams[1].profile, "LC");
}

TEST_F(CoreMedia, ProbeMissingFileFails) {
    lp::MediaInfo mi;
    std::string err;
    EXPECT_FALSE(lp::probe((dir / "does_not_exist.mp4").string(), mi, &err));
    EXPECT_FALSE(err.empty());
}

TEST_F(CoreMedia, HeadlessPlaybackCountsFrames) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(false));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.realtime = false;
    o.convertRgba = true;
    o.hwaccel = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    EXPECT_TRUE(p.isTsSource());
    EXPECT_FALSE(p.isLive());
    EXPECT_NEAR(p.duration(), 2.0, 0.2);
    const lp::PlayerStats st = p.stats();
    p.close();
    EXPECT_EQ(c.videoFrames, 50u);
    EXPECT_EQ(st.videoFramesPresented, 50u);
    EXPECT_EQ(st.videoFramesDropped, 0u);
    EXPECT_GT(c.audioBlocks, 50u);
    EXPECT_GE(c.infoCount, 1);
    EXPECT_GT(c.packets.load(), 100u);
    ASSERT_FALSE(c.frames.empty());
    auto f = c.frames.back();
    EXPECT_EQ(f->width, 1280);
    EXPECT_EQ(f->height, 720);
    EXPECT_EQ(f->rgba.size(), 1280u * 720u * 4u);
    ASSERT_TRUE(f->scope);
    EXPECT_EQ(f->scope->width, 640);
    EXPECT_EQ(f->scope->height, 360);
    EXPECT_EQ(f->scope->matrix, 709);
    EXPECT_FALSE(f->scope->fullRange);
    EXPECT_GT(f->packetSize, 0);
    ASSERT_TRUE(c.lastAudio);
    EXPECT_EQ(c.lastAudio->channels, 2);
    EXPECT_EQ(c.lastAudio->sampleRate, 48000);
    ASSERT_EQ(c.lastAudio->channelNames.size(), 2u);
    EXPECT_EQ(c.lastAudio->channelNames[0], "L");
    const lp::TsSnapshot ts = p.tsSnapshot();
    EXPECT_GT(ts.totalPackets, 0u);
    const lp::MeterSnapshot m = p.audioMeters();
    EXPECT_EQ(m.channels, 2);
}

TEST_F(CoreMedia, RealtimePlaybackIsPaced) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.convertRgba = false;
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const lp::PlayerStats st = p.stats();
    p.close();
    EXPECT_GT(el, 1.6);
    EXPECT_LT(el, 4.0);
    EXPECT_GE(st.videoFramesPresented, 45u);
}

TEST_F(CoreMedia, TimecodeFromMpeg2Gop) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(false));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.realtime = false;
    o.convertRgba = false;
    o.decodeAudio = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    p.close();
    bool first = false;
    for (auto& e : c.events)
        if (e.type == lp::EventType::Timecode && e.data.value("timecode", "") == "10:00:00:00") first = true;
    EXPECT_TRUE(first);
    ASSERT_GE(c.frames.size(), 50u);
    EXPECT_EQ(c.frames[0]->timecode, "10:00:00:00");
    EXPECT_EQ(c.frames[25]->timecode, "10:00:01:00");
    EXPECT_EQ(c.frames[49]->timecode, "10:00:01:24");
    for (auto& e : c.events) EXPECT_EQ(e.title.find("discontinuity"), std::string::npos) << e.title;
}

TEST_F(CoreMedia, TimecodeFromMovTmcd) {
    lp::MediaInfo mi;
    std::string err;
    ASSERT_TRUE(lp::probe((dir / "tc.mov").string(), mi, &err)) << err;
    bool found = false;
    for (auto& s : mi.streams)
        if (s.mediaType == "video") found = s.timecode == "01:02:03:04";
    EXPECT_TRUE(found);

    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(false));
    lp::OpenOptions o;
    o.url = (dir / "tc.mov").string();
    o.realtime = false;
    o.convertRgba = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    p.close();
    ASSERT_GE(c.frames.size(), 25u);
    EXPECT_EQ(c.frames[0]->timecode, "01:02:03:04");
    EXPECT_EQ(c.frames[10]->timecode, "01:02:03:14");
}

TEST_F(CoreMedia, RawRecorderIsByteExactWithSplit) {
    const fs::path out = dir / "rec_raw";
    fs::remove_all(out);
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(false));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.decodeVideo = false;
    o.decodeAudio = false;
    ASSERT_TRUE(p.open(o));
    lp::RecordOptions ro;
    ro.directory = out.string();
    ro.fileName = "dump.ts";
    ro.splitBytes = 188 * 500;
    std::string err;
    ASSERT_TRUE(p.startRecording(ro, &err)) << err;
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    p.stopRecording();
    const lp::RecordingStatus rs = p.recordingStatus();
    p.close();
    EXPECT_TRUE(rs.rawMode);
    EXPECT_FALSE(rs.active);
    const auto src = readAll(dir / "mpeg2_tc.ts");
    EXPECT_EQ(rs.bytesWritten, src.size());
    EXPECT_GE(rs.fileCount, 2);
    std::vector<char> cat;
    for (int i = 1; i <= rs.fileCount; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "dump_%03d.ts", i);
        auto part = readAll(out / name);
        ASSERT_FALSE(part.empty()) << name;
        EXPECT_EQ((unsigned char)part[0], 0x47) << name;
        if (i < rs.fileCount) {
            EXPECT_EQ(part.size(), 188u * 500u);
        }
        cat.insert(cat.end(), part.begin(), part.end());
    }
    EXPECT_TRUE(cat == src);
    int recEvents = 0;
    for (auto& e : c.events)
        if (e.type == lp::EventType::Recording) ++recEvents;
    EXPECT_GE(recEvents, 3); // start, split(s), stop
}

TEST_F(CoreMedia, RemuxRecorderWritesPlayableFile) {
    const fs::path out = dir / "rec_remux";
    fs::remove_all(out);
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = (dir / "six.mkv").string();
    o.convertRgba = false; // realtime playback: the recorder is armed long before the file ends
    ASSERT_TRUE(p.open(o));
    lp::RecordOptions ro;
    ro.directory = out.string();
    std::string err;
    ASSERT_TRUE(p.startRecording(ro, &err)) << err;
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
    p.stopRecording();
    const lp::RecordingStatus rs = p.recordingStatus();
    p.close();
    for (auto& e : c.events)
        if (e.type == lp::EventType::Error || e.type == lp::EventType::Recording) std::cerr << "event: " << e.title << "\n";
    EXPECT_FALSE(rs.rawMode);
    EXPECT_GT(rs.bytesWritten, 10000u);
    ASSERT_FALSE(rs.currentFile.empty());
    EXPECT_EQ(fs::path(rs.currentFile).extension(), ".ts");
    EXPECT_EQ(fs::path(rs.currentFile).filename().string().rfind("file_six_", 0), 0u);
    lp::MediaInfo mi;
    ASSERT_TRUE(lp::probe(rs.currentFile, mi, &err)) << err;
    EXPECT_EQ(mi.container.formatName, "mpegts");
    ASSERT_EQ(mi.streams.size(), 2u);
    EXPECT_EQ(mi.streams[0].codecName, "mpeg2video");
}

TEST_F(CoreMedia, DeinterlaceInterlacedFrames) {
    lptest::MediaSpec spec;
    spec.path = (dir / "interlaced.ts").string();
    spec.interlaced = true;
    spec.width = 720;
    spec.height = 576;
    spec.audioChannels = 0;
    spec.seconds = 1.0;
    ASSERT_EQ(lptest::makeMedia(spec), "");
    for (int mode : {-1, 0, 1}) {
        Collector c;
        lp::Player p(&c, lp::makeNullAudioOutput(false));
        lp::OpenOptions o;
        o.url = spec.path;
        o.realtime = false;
        o.hwaccel = false;
        o.deinterlace = mode;
        ASSERT_TRUE(p.open(o));
        ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 20)) << c.error;
        p.close();
        ASSERT_EQ(c.videoFrames, 25u) << "mode " << mode; // one output per input, last one flushed at EOF
        int deint = 0, inter = 0;
        for (auto& f : c.frames) {
            deint += f->deinterlaced;
            inter += f->interlaced;
            EXPECT_EQ(f->rgba.size(), 720u * 576u * 4u);
            ASSERT_TRUE(f->scope);
        }
        EXPECT_EQ(inter, 25) << "mode " << mode;
        EXPECT_EQ(deint, mode == 0 ? 0 : 25) << "mode " << mode;
        // pts order preserved through the filter
        for (size_t i = 1; i < c.frames.size(); ++i) EXPECT_GT(c.frames[i]->pts, c.frames[i - 1]->pts);
    }
}

class CoreSeek : public CoreMedia, public ::testing::WithParamInterface<const char*> {};
INSTANTIATE_TEST_SUITE_P(Files, CoreSeek, ::testing::Values("six.mkv", "mpeg2_tc.ts"));

TEST_P(CoreSeek, SeekWhilePlaying) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = (dir / GetParam()).string();
    o.convertRgba = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Playing, 10));
    std::this_thread::sleep_for(200ms);
    ASSERT_TRUE(p.seek(1.0));
    std::this_thread::sleep_for(500ms);
    const lp::PlayerStats st = p.stats();
    double start = p.info().container.startTime;
    if (std::isnan(start)) start = 0;
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 10)) << c.error;
    p.close();
    EXPECT_GE(st.position - start, 0.95);
    EXPECT_LT(st.position - start, 2.0);
}

TEST_F(CoreMedia, PauseFreezesPosition) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.convertRgba = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Playing, 10));
    std::this_thread::sleep_for(300ms);
    p.setPaused(true);
    std::this_thread::sleep_for(100ms);
    const double a = p.stats().position;
    std::this_thread::sleep_for(400ms);
    const double b = p.stats().position;
    EXPECT_EQ(p.state(), lp::PlayerState::Paused);
    EXPECT_DOUBLE_EQ(a, b);
    p.setPaused(false);
    std::this_thread::sleep_for(300ms);
    EXPECT_GT(p.stats().position, b);
    p.close();
}

namespace {
// Drives Player::stepFrame and waits (with a timeout) for the stepped frame to be presented.
struct Stepper {
    Collector& c;
    lp::Player& p;
    uint64_t count() {
        std::lock_guard<std::mutex> lk(c.mu);
        return c.videoFrames;
    }
    double lastPts() {
        std::lock_guard<std::mutex> lk(c.mu);
        return c.frames.empty() ? NAN : c.frames.back()->pts;
    }
    // wait until no frame was presented for `quiet` seconds (max `sec`)
    void settle(double quiet = 0.1, double sec = 3.0) {
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t n = count();
        auto lastChange = t0;
        while (std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(sec)) {
            std::this_thread::sleep_for(10ms);
            const uint64_t m = count();
            if (m != n) n = m, lastChange = std::chrono::steady_clock::now();
            else if (std::chrono::steady_clock::now() - lastChange > std::chrono::duration<double>(quiet)) return;
        }
    }
    // one step; returns the new frame's pts (NaN on refusal/timeout). *extra = frames beyond one.
    double step(int dir, int* extra = nullptr) {
        const uint64_t n0 = count();
        if (!p.stepFrame(dir)) return NAN;
        const auto t0 = std::chrono::steady_clock::now();
        while (count() == n0) {
            if (std::chrono::steady_clock::now() - t0 > 5s) return NAN;
            std::this_thread::sleep_for(2ms);
        }
        settle();
        if (extra) *extra = (int)(count() - n0) - 1;
        return lastPts();
    }
};
} // namespace

TEST_F(CoreMedia, FrameStepForwardAndBack) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    EXPECT_FALSE(p.stepFrame(1)); // nothing open
    EXPECT_FALSE(p.stepFrame(-1));
    lp::OpenOptions o;
    o.url = (dir / "mpeg2_tc.ts").string();
    o.convertRgba = false;
    ASSERT_TRUE(p.open(o));
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Playing, 10));
    Stepper s{c, p};
    const auto t0 = std::chrono::steady_clock::now();
    while (s.count() < 5 && std::chrono::steady_clock::now() - t0 < 5s) std::this_thread::sleep_for(5ms);
    ASSERT_GE(s.count(), 5u);
    p.setPaused(true);
    s.settle();
    ASSERT_EQ(p.state(), lp::PlayerState::Paused);
    const double fd = 0.04;
    const double tol = 0.002;

    std::vector<double> pts{s.lastPts()};
    ASSERT_FALSE(std::isnan(pts[0]));
    for (int i = 0; i < 5; ++i) {
        int extra = -1;
        const double t = s.step(+1, &extra);
        ASSERT_FALSE(std::isnan(t)) << "forward step " << i << " timed out";
        EXPECT_EQ(extra, 0) << "forward step " << i;
        EXPECT_NEAR(t - pts.back(), fd, tol) << "forward step " << i;
        EXPECT_EQ(p.state(), lp::PlayerState::Paused);
        pts.push_back(t);
    }
    EXPECT_NEAR(p.frameDuration(), fd, 1e-6);
    for (int i = 1; i <= 2; ++i) {
        int extra = -1;
        const double t = s.step(-1, &extra);
        ASSERT_FALSE(std::isnan(t)) << "back step " << i << " timed out";
        EXPECT_EQ(extra, 0) << "back step " << i << ": only the target frame may be presented";
        EXPECT_NEAR(t, pts[pts.size() - 1 - i], tol) << "back step " << i;
        EXPECT_EQ(p.state(), lp::PlayerState::Paused);
    }

    // back across GOP boundaries (gop 12, 2 B-frames: frames 11/23 precede I12/I24 in display order)
    const double first = p.startTime();
    ASSERT_FALSE(std::isnan(first));
    auto idx = [&](double t) { return (int)std::lround((t - first) / fd); };
    for (int key : {12, 24}) {
        ASSERT_TRUE(p.seekPts(first)); // a plain seek may land on a later keyframe: start over
        s.settle(0.3);
        int cur = idx(s.lastPts());
        for (int guard = 0; cur < key + 1 && guard < 60; ++guard) {
            const double t = s.step(+1);
            ASSERT_FALSE(std::isnan(t));
            cur = idx(t);
        }
        ASSERT_EQ(cur, key + 1);
        for (int want : {key, key - 1, key - 2}) {
            int extra = -1;
            const double t = s.step(-1, &extra);
            ASSERT_FALSE(std::isnan(t)) << "back to frame " << want << " timed out";
            EXPECT_EQ(idx(t), want) << "pts " << t;
            EXPECT_NEAR(t, first + want * fd, tol);
            EXPECT_EQ(extra, 0) << "back to frame " << want;
        }
    }

    // fast repeated back presses accumulate: three presses land three frames back
    {
        const int cur = idx(s.lastPts());
        ASSERT_TRUE(p.stepFrame(-1));
        ASSERT_TRUE(p.stepFrame(-1));
        ASSERT_TRUE(p.stepFrame(-1));
        const auto t1 = std::chrono::steady_clock::now();
        while (idx(s.lastPts()) != cur - 3 && std::chrono::steady_clock::now() - t1 < 5s) std::this_thread::sleep_for(5ms);
        EXPECT_EQ(idx(s.lastPts()), cur - 3);
    }

    // stepping while playing pauses; resuming after forward steps plays on to the end
    p.setPaused(false);
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Playing, 2));
    const double t = s.step(+1);
    ASSERT_FALSE(std::isnan(t));
    EXPECT_EQ(p.state(), lp::PlayerState::Paused);
    ASSERT_FALSE(std::isnan(s.step(+1)));
    const double before = s.lastPts();
    p.setPaused(false);
    ASSERT_TRUE(c.waitFor(lp::PlayerState::Ended, 10)) << c.error;
    {
        // playback resumed right after the stepped frame (no replay from an earlier keyframe)
        std::lock_guard<std::mutex> lk(c.mu);
        auto it = std::find_if(c.frames.begin(), c.frames.end(), [&](auto& f) { return f->pts == before; });
        ASSERT_NE(it, c.frames.end());
        ASSERT_NE(it + 1, c.frames.end());
        EXPECT_NEAR((*(it + 1))->pts - before, fd, tol);
    }
    p.close();
    EXPECT_FALSE(p.stepFrame(1));
}

TEST(CoreLifecycle, FrameStepRefusedForLive) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = "udp://127.0.0.1:45996"; // nobody sends here
    o.openTimeoutSec = 30;
    ASSERT_TRUE(p.open(o));
    EXPECT_FALSE(p.stepFrame(1));
    EXPECT_FALSE(p.stepFrame(-1));
    p.close();
}

TEST(CoreLifecycle, NdiWithoutSdkFailsCleanly) {
#if !defined(LP_HAVE_NDI)
    Collector c;
    lp::Player p(&c, nullptr);
    lp::OpenOptions o;
    o.url = "ndi://MY-PC (Source 1)";
    EXPECT_FALSE(p.open(o));
    EXPECT_EQ(p.state(), lp::PlayerState::Error);
    EXPECT_NE(c.error.find("NDI support not built"), std::string::npos);
#endif
}

TEST(CoreLifecycle, CloseWhileOpeningIsPrompt) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = "udp://127.0.0.1:45999"; // nobody sends here
    o.openTimeoutSec = 30;
    ASSERT_TRUE(p.open(o));
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(p.state(), lp::PlayerState::Opening);
    const auto t0 = std::chrono::steady_clock::now();
    p.close();
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(el, 1.0);
    EXPECT_EQ(p.state(), lp::PlayerState::Idle);
}

TEST(CoreLifecycle, OpenTimeoutReportsError) {
    Collector c;
    lp::Player p(&c, lp::makeNullAudioOutput(true));
    lp::OpenOptions o;
    o.url = "udp://127.0.0.1:45998";
    o.openTimeoutSec = 0.5;
    ASSERT_TRUE(p.open(o));
    EXPECT_TRUE(c.waitFor(lp::PlayerState::Error, 5));
    EXPECT_NE(c.error.find("timeout"), std::string::npos) << c.error;
    p.close();
}

TEST(CoreLifecycle, VersionInfo) {
    const std::string v = lp::ffmpegVersionInfo();
    EXPECT_NE(v.find("libavcodec"), std::string::npos);
    EXPECT_STREQ(lp::toString(lp::PlayerState::Playing), "playing");
}

// Pre-roll larger than the live backlog cap must not cause live data loss after the seam, and a
// disk-stall overflow must drop whole packets only.
#include "Recorder.h"
TEST(CoreRecorder, PrerollSeamIsByteExact) {
    namespace fs = std::filesystem;
    const fs::path dir = lptest::tempDir() / "seam";
    fs::create_directories(dir);
    lp::detail::RawRecorder rec;
    rec.setPreroll(3600);
    uint64_t seq = 0;
    std::vector<uint8_t> pkt(188 * 7);
    auto make = [&] {
        for (int k = 0; k < 7; ++k) {
            uint8_t* b = pkt.data() + 188 * k;
            b[0] = 0x47; b[1] = 0x01; b[2] = 0x00; b[3] = 0x10;
            for (int i = 4; i + 8 <= 188; i += 8) memcpy(b + i, &seq, 8);
            ++seq;
        }
    };
    for (size_t n = 0; n < (300u << 20); n += pkt.size()) { make(); rec.feed(pkt.data(), pkt.size()); }
    lp::RecordOptions o;
    o.directory = dir.string();
    o.fileName = "rec.ts";
    std::string err;
    ASSERT_TRUE(rec.start(o, "x", &err)) << err;
    for (size_t n = 0; n < (20u << 20); n += pkt.size()) { make(); rec.feed(pkt.data(), pkt.size()); }
    rec.stop();
    const auto st = rec.status();
    EXPECT_EQ(st.droppedBytes, 0u);
    EXPECT_EQ(st.bytesWritten, seq * 188);
    EXPECT_EQ(fs::file_size(dir / "rec.ts"), seq * 188);
    fs::remove_all(dir);
}

TEST(CoreSharedClock, PlayPauseSeekDrive) {
    lp::SharedClock c;
    EXPECT_FALSE(c.valid());
    EXPECT_TRUE(std::isnan(c.now()));
    c.seek(10.0);
    EXPECT_NEAR(c.now(), 10.0, 1e-6); // positioned but paused
    c.play();
    std::this_thread::sleep_for(200ms);
    EXPECT_NEAR(c.now(), 10.2, 0.05);
    c.pause();
    const double p = c.now();
    std::this_thread::sleep_for(100ms);
    EXPECT_DOUBLE_EQ(c.now(), p);
    c.play();
    c.drive(c.now() + 1.0); // large error snaps
    EXPECT_NEAR(c.now(), p + 1.0, 0.02);
    const double before = c.now();
    c.drive(before + 0.05); // small error is pulled in gently
    EXPECT_LT(c.now() - before, 0.02);
    const unsigned g = c.generation();
    c.seek(0);
    EXPECT_EQ(c.generation(), g + 1);
}

// Two Players on the same file presenting against one SharedClock stay within a frame of each
// other; a clock offset shifts one of them by exactly that offset.
TEST_F(CoreMedia, SharedClockKeepsPlayersInSync) {
    lptest::MediaSpec spec;
    spec.path = (dir / "sync6s.ts").string();
    spec.seconds = 6.0;
    spec.width = 640;
    spec.height = 360;
    ASSERT_EQ(lptest::makeMedia(spec), "");
    for (double extra : {0.0, 0.5}) {
        auto clock = std::make_shared<lp::SharedClock>();
        Collector ca, cb;
        lp::Player a(&ca, lp::makeNullAudioOutput(true)), b(&cb, lp::makeNullAudioOutput(true));
        lp::OpenOptions o;
        o.url = spec.path;
        o.convertRgba = false;
        o.computeScope = false;
        o.sharedClock = clock;
        lp::OpenOptions ob = o;
        ob.audioEnabled = false; // only A is audible -> A drives the clock
        ASSERT_TRUE(a.open(o));
        ASSERT_TRUE(b.open(ob));
        ASSERT_TRUE(ca.waitFor(lp::PlayerState::Playing, 10));
        ASSERT_TRUE(cb.waitFor(lp::PlayerState::Playing, 10));
        a.setClockOffset(a.startTime());
        b.setClockOffset(b.startTime() + extra); // B shows media `extra` seconds later
        clock->seek(0);
        clock->play();
        std::this_thread::sleep_for(800ms);
        double maxErr = 0;
        int samples = 0;
        for (int i = 0; i < 50; ++i) { // 2.5 s
            std::this_thread::sleep_for(50ms);
            const double pa = a.stats().position - a.startTime(), pb = b.stats().position - b.startTime();
            if (std::isnan(pa) || std::isnan(pb)) continue;
            maxErr = std::max(maxErr, std::fabs((pb - pa) - extra));
            ++samples;
        }
        const auto sa = a.stats(), sb = b.stats();
        a.close();
        b.close();
        EXPECT_GT(samples, 40);
        EXPECT_LE(maxErr, 0.045) << "offset " << extra; // one frame at 25 fps + sampling slack
        // with an offset B legitimately skips the first `extra` seconds (late frames are dropped)
        if (extra == 0.0) EXPECT_LE(sa.videoFramesDropped + sb.videoFramesDropped, 2u);
        else EXPECT_LE(sa.videoFramesDropped, 1u);
        std::cerr << "offset " << extra << ": max sync error " << maxErr * 1000 << " ms, drops A=" << sa.videoFramesDropped << " B=" << sb.videoFramesDropped << "\n";
    }
}
