#pragma once
#include <cstdint>

namespace abser {
// Only consulted at a natural end while Abser is in the background. The
// current pass always finishes, and the first replay is always allowed.
class BackgroundVideoLoops {
  public:
    void reset(uint64_t now) {
        started = now;
        replays = 0;
    }
    bool allowReplay(double durationSeconds, uint64_t now) {
        constexpr unsigned seconds = 15 * 60;
        if (durationSeconds > seconds) return true;
        if (replays >= 50 || (replays && now - started >= seconds * 1000)) return false;
        ++replays;
        return true;
    }
  private:
    uint64_t started = 0;
    unsigned replays = 0;
};
} // namespace abser
