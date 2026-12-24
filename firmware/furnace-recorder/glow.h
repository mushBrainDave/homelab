// Finds the ignitor's glow in the camera picture.
//
// Plain C++ with no Arduino code, so test/glow_replay.cpp can run the same logic
// over recorded files. Feed it about one picture a second, starting when the
// inducer starts.
//
// The camera sees the glow only as thin orange streaks in a dark picture, so it
// counts orange pixels. Those already there when the inducer starts are ignored,
// which rules out a steady warm lamp.
#pragma once

#include <algorithm>
#include <stdint.h>

class GlowFinder {
 public:
  uint32_t orange = 0;                 // orange pixels in the latest picture
  float meanR = 0, meanG = 0, meanB = 0;
  bool ready = false;                  // enough pictures seen to judge
  bool glowing = false;

  void reset() {
    pictures = before = streak = 0;
    ready = glowing = false;
  }

  // 8-bit pixels in red, green, blue order, as the board's JPEG decoder gives them.
  void measure(const uint8_t *rgb, uint32_t pixels) {
    uint32_t r = 0, g = 0, b = 0;
    orange = 0;
    for (uint32_t i = 0; i < pixels; i++, rgb += 3) {
      r += rgb[0];
      g += rgb[1];
      b += rgb[2];
      // The last test rejects the purple noise of a dim, bluish room.
      if (rgb[0] >= 24 && rgb[0] >= std::max(rgb[1], rgb[2]) + 12 && 4 * rgb[0] >= 7 * rgb[2]) orange++;
    }
    meanR = (float)r / pixels;
    meanG = (float)g / pixels;
    meanB = (float)b / pixels;
  }

  // Call after measure() while the inducer runs.
  void judge() {
    if (pictures < 3) {
      before = std::max(before, orange);
      ready = ++pictures == 3;
      return;
    }
    // The recorded glow gave 114-501, a dark picture 0-3 and a dim room up to 23.
    bool now = orange >= before + 40;
    streak = now == glowing ? 0 : streak + 1;
    if (streak == 3) {
      glowing = now;
      streak = 0;
    }
  }

 private:
  uint32_t pictures = 0, before = 0, streak = 0;
};
