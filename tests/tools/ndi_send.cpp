// ndi_send: NDI test source for the integration tests (built only with the NDI SDK).
//   ndi_send [--name NAME] [--seconds N] [--no-audio] [--no-tc | --no-video-tc | --no-audio-tc] [--tc-start HH:MM:SS:FF] [--fields] [--1080i]
// Sends 1280x720p25 UYVY moving colour bars + 1 kHz stereo tone + incrementing timecode.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "NdiLib.h"
#include "NdiTestSender.h"

static std::atomic<bool> g_stop{false};
static void onSignal(int) { g_stop = true; }

int main(int argc, char** argv) {
    lp::test::NdiTestSender::Options o;
    o.seconds = 10;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--name" && i + 1 < argc) o.name = argv[++i];
        else if (a == "--seconds" && i + 1 < argc) o.seconds = std::atof(argv[++i]);
        else if (a == "--no-audio") o.audio = false;
        else if (a == "--no-video-tc") o.videoTc = false;
        else if (a == "--no-audio-tc") o.audioTc = false;
        else if (a == "--no-tc") o.videoTc = o.audioTc = false;
        else if (a == "--fields") o.fields = true;                        // field_0 + field_1 per frame
        else if (a == "--1080i") o.width = 1920, o.height = 1080, o.fpsN = 30000, o.fpsD = 1001, o.fields = true;
        else if (a == "--tc-start" && i + 1 < argc) {   // HH:MM:SS:FF at 25 fps
            int h = 0, m = 0, sec = 0, f = 0;
            std::sscanf(argv[++i], "%d:%d:%d:%d", &h, &m, &sec, &f);
            o.tcStart = ((int64_t)((h * 60 + m) * 60 + sec) * 25 + f) * 10000000LL / 25;
        }
        else {
            std::cerr << "usage: ndi_send [--name NAME] [--seconds N (0 = until killed)] [--no-audio] [--no-tc | --no-video-tc | --no-audio-tc] [--tc-start HH:MM:SS:FF] [--fields] [--1080i]\n";
            return 1;
        }
    }
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    if (!lp::ndiAvailable()) {
        std::cerr << "NDI unavailable: " << lp::ndiStatus() << "\n";
        return 3;
    }
    lp::test::NdiTestSender s;
    std::string err;
    if (!s.start(o, &err)) {
        std::cerr << "error: " << err << "\n";
        return 2;
    }
    std::cerr << "sending NDI source \"" << o.name << "\" for " << o.seconds << " s\n";
    while (!g_stop && s.running()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    s.stop();
    std::cerr << "sent " << s.framesSent() << " frames\n";
    return 0;
}
