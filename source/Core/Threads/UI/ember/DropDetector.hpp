// Drop detection for Ember: near weightlessness followed by an impact, or a long fall on its own.
#pragma once
#include <stdint.h>

namespace Ember {
class DropDetector {
public:
  // One accelerometer sample, `g` is the reading at 1 g. Returns true once for each drop.
  bool update(uint32_t nowMs, int32_t x, int32_t y, int32_t z, int32_t g) {
    if (x == y && y == z) {
      return false; // a dead bus reads as three equal values, not as a fall
    }
    const uint32_t mag2 = x * x + y * y + z * z;
    const uint32_t g2   = g * g;
    if (mag2 < (falling ? g2 / 4 : g2 * 4 / 25)) { // below 0.4 g to start, 0.5 g to continue
      if (!falling) {
        falling = true;
        fired   = false;
        start   = nowMs;
      }
      end      = nowMs;
      flightMs = end - start;
      if (!fired && flightMs >= LONG_FALL_MS) {
        fired = true;
        return true;
      }
      return false;
    }
    if (falling) {
      falling = false;
      armed   = !fired && flightMs >= SHORT_FALL_MS;
    }
    if (armed) {
      if (nowMs - end > IMPACT_WINDOW_MS) {
        armed = false;
      } else if (mag2 > g2 * 81 / 25) { // above 1.8 g
        armed = false;
        return true;
      }
    }
    return false;
  }

private:
  static constexpr uint32_t SHORT_FALL_MS = 110, LONG_FALL_MS = 220, IMPACT_WINDOW_MS = 250;
  uint32_t                  start = 0, end = 0, flightMs = 0;
  bool                      falling = false, fired = false, armed = false;
};
} // namespace Ember
