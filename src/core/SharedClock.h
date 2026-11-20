#pragma once
// Master media clock shared by several Players (multiviewer "synced" mode).
//
// now() returns the master media time in seconds on a common timeline (0 = alignment origin, e.g.
// "every file's first frame"). Each Player maps it onto its own stream timeline with
// OpenOptions::clockOffsetSec / Player::setClockOffset: a tile presents the frame whose
// pts == now() + offset. The clock free-runs on the steady clock while playing; the Player whose
// audio is audible drives it (Player calls drive() with its lip-synced audio clock) so the audible
// tile stays in lip-sync and the others follow. Thread-safe.
#include <chrono>
#include <cmath>
#include <mutex>

namespace lp {

class SharedClock {
public:
    // NaN until the clock has been positioned with seek()/play().
    double now() const {
        std::lock_guard<std::mutex> lk(m_);
        return nowLocked();
    }
    bool valid() const {
        std::lock_guard<std::mutex> lk(m_);
        return valid_;
    }
    bool paused() const {
        std::lock_guard<std::mutex> lk(m_);
        return paused_;
    }
    // Starts (or resumes) running from the current position (0 if never positioned).
    void play() {
        std::lock_guard<std::mutex> lk(m_);
        const double p = valid_ ? nowLocked() : 0.0;
        valid_ = true;
        paused_ = false;
        anchor(p);
    }
    void pause() {
        std::lock_guard<std::mutex> lk(m_);
        if (valid_) anchor(nowLocked());
        paused_ = true;
    }
    // Jumps to a media position; keeps the play/pause state. Bumps generation().
    void seek(double mediaPos) {
        std::lock_guard<std::mutex> lk(m_);
        valid_ = true;
        anchor(mediaPos);
        ++generation_;
    }
    void setRate(double r) {
        std::lock_guard<std::mutex> lk(m_);
        if (valid_) anchor(nowLocked());
        rate_ = r > 0 ? r : 1.0;
    }
    double rate() const {
        std::lock_guard<std::mutex> lk(m_);
        return rate_;
    }
    // Driver correction (audible tile's audio clock, already mapped to master time): small errors
    // are pulled in gently, large ones (seek, underrun, driver change) snap.
    void drive(double mediaTime) {
        if (std::isnan(mediaTime)) return;
        std::lock_guard<std::mutex> lk(m_);
        if (!valid_ || paused_) return;
        const double cur = nowLocked();
        const double err = mediaTime - cur;
        anchor(std::fabs(err) > 0.15 ? mediaTime : cur + err * 0.05);
    }
    unsigned generation() const {
        std::lock_guard<std::mutex> lk(m_);
        return generation_;
    }

private:
    static double steady() {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }
    double nowLocked() const {
        if (!valid_) return NAN;
        if (paused_) return base_;
        return base_ + (steady() - baseTime_) * rate_;
    }
    void anchor(double pos) {
        base_ = pos;
        baseTime_ = steady();
    }
    mutable std::mutex m_;
    bool valid_ = false, paused_ = true;
    double base_ = 0, baseTime_ = 0, rate_ = 1.0;
    unsigned generation_ = 0;
};

} // namespace lp
