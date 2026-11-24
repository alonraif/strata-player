#pragma once
// NDI test source (test tools / tests only, needs LP_HAVE_NDI): 1280x720p25 UYVY colour bars with a
// moving white box, 1 kHz stereo tone at -20 dBFS (48 kHz) and an incrementing timecode starting at
// 00:00:00:00 (NDI timecode = frame * 10^7 / fps). Uses the dynamically loaded NDI runtime.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "NdiApi.h"

namespace lp::test {

class NdiTestSender {
public:
    struct Options {
        std::string name = "STRATA-TEST";
        int width = 1280, height = 720;
        int fpsN = 25, fpsD = 1;
        int sampleRate = 48000, channels = 2;
        bool audio = true;
        // stamp a timecode on video / audio frames; false = NDIlib_send_timecode_synthesize (no timecode)
        bool videoTc = true, audioTc = true;
        bool fields = false;  // send each frame as two fields (field_0 + field_1), like interlaced NDI sources
        int64_t tcStart = 0;  // first timecode, 100 ns units (e.g. 10:00:00:00 = 360000000000)
        double seconds = 0; // 0 = until stop()
    };
    ~NdiTestSender() { stop(); }

    bool start(const Options& o, std::string* err = nullptr) {
        api_ = lp::detail::ndiApi();
        if (!api_) {
            if (err) *err = "NDI runtime unavailable";
            return false;
        }
        o_ = o;
        NDIlib_send_create_t sc;
        sc.p_ndi_name = o_.name.c_str();
        sc.p_groups = nullptr;
        sc.clock_video = !o_.fields;  // send_video paces us at the frame rate (fields: paced below)
        sc.clock_audio = false;
        send_ = api_->send_create(&sc);
        if (!send_) {
            if (err) *err = "NDIlib_send_create failed";
            return false;
        }
        stop_ = false;
        th_ = std::thread([this] { run(); });
        return true;
    }
    void stop() {
        stop_ = true;
        if (th_.joinable()) th_.join();
        if (send_) api_->send_destroy(send_), send_ = nullptr;
    }
    bool running() const { return !finished_.load(); }
    int64_t framesSent() const { return frames_.load(); }

private:
    void run() {
        const int w = o_.width, h = o_.height;
        const int stride = w * 2;
        std::vector<uint8_t> bars((size_t)stride * h), pic((size_t)stride * h);
        // 75% colour bars (BT.709 limited range Y, Cb, Cr)
        static const uint8_t yuv[8][3] = {{180, 128, 128}, {168, 44, 136}, {145, 147, 44}, {133, 63, 52},
                                          {63, 193, 204},  {51, 109, 212}, {28, 212, 120}, {16, 128, 128}};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; x += 2) {
                const int b = std::min(7, x * 8 / w);
                uint8_t* p = &bars[(size_t)y * stride + (size_t)x * 2];
                p[0] = yuv[b][1];
                p[1] = yuv[b][0];
                p[2] = yuv[b][2];
                p[3] = yuv[b][0];
            }
        const double fps = (double)o_.fpsN / o_.fpsD;
        const int spf = (int)std::lround(o_.sampleRate / fps);
        std::vector<float> audio((size_t)spf * o_.channels);
        int64_t sample = 0;
        const int64_t total = o_.seconds > 0 ? (int64_t)std::llround(o_.seconds * fps) : INT64_MAX;
        const int box = h / 6;
        const auto t0 = std::chrono::steady_clock::now();
        for (int64_t n = 0; n < total && !stop_; ++n) {
            memcpy(pic.data(), bars.data(), pic.size());
            const int bx = (int)((n * 8) % (w - box)) & ~1, by = (h - box) / 2;
            for (int y = by; y < by + box; ++y) {
                uint8_t* p = &pic[(size_t)y * stride + (size_t)bx * 2];
                for (int x = 0; x < box; x += 2, p += 4) p[0] = 128, p[1] = 235, p[2] = 128, p[3] = 235;
            }
            const int64_t tc = o_.tcStart + (int64_t)std::llround((double)n * 1e7 / fps);
            if (o_.audio) {
                for (int c = 0; c < o_.channels; ++c)
                    for (int i = 0; i < spf; ++i)
                        audio[(size_t)c * spf + i] = 0.1f * (float)std::sin(2.0 * M_PI * 1000.0 * (double)(sample + i) / o_.sampleRate);
                sample += spf;
                NDIlib_audio_frame_v3_t a;
                a.sample_rate = o_.sampleRate;
                a.no_channels = o_.channels;
                a.no_samples = spf;
                a.timecode = o_.audioTc ? tc : NDIlib_send_timecode_synthesize;
                a.FourCC = NDIlib_FourCC_audio_type_FLTP;
                a.p_data = reinterpret_cast<uint8_t*>(audio.data());
                a.channel_stride_in_bytes = spf * (int)sizeof(float);
                api_->send_send_audio_v3(send_, &a);
            }
            NDIlib_video_frame_v2_t v;
            v.xres = w;
            v.yres = h;
            v.FourCC = NDIlib_FourCC_video_type_UYVY;
            v.frame_rate_N = o_.fpsN;
            v.frame_rate_D = o_.fpsD;
            v.picture_aspect_ratio = (float)w / (float)h;
            v.frame_format_type = NDIlib_frame_format_type_progressive;
            v.timecode = o_.videoTc ? tc : NDIlib_send_timecode_synthesize;
            v.p_data = pic.data();
            v.line_stride_in_bytes = stride;
            if (!o_.fields) {
                api_->send_send_video_v2(send_, &v); // clocked: returns at the frame rate
            } else {
                // two half-height fields from the even / odd lines, then wait for the next frame time
                v.yres = h / 2;
                v.line_stride_in_bytes = stride * 2;
                v.frame_format_type = NDIlib_frame_format_type_field_0;
                api_->send_send_video_v2(send_, &v);
                v.p_data = pic.data() + stride;
                v.frame_format_type = NDIlib_frame_format_type_field_1;
                api_->send_send_video_v2(send_, &v);
                std::this_thread::sleep_until(t0 + std::chrono::microseconds((int64_t)std::llround((double)(n + 1) * 1e6 / fps)));
            }
            ++frames_;
        }
        finished_ = true;
    }

    const NDIlib_v6* api_ = nullptr;
    NDIlib_send_instance_t send_ = nullptr;
    Options o_;
    std::thread th_;
    std::atomic<bool> stop_{false}, finished_{false};
    std::atomic<int64_t> frames_{0};
};

} // namespace lp::test
