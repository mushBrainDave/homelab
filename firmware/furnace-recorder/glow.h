// Finds the ignitor's glow in the camera picture.
//
// Plain C++ with no Arduino code, so test/glow_replay.cpp can run the same logic
// over recorded files. Feed it about one picture a second, starting when the
// inducer starts.
//
// The camera sees the glow only as thin orange streaks in a dark picture. Noise is
// spread over the whole picture but the streaks are not, so it counts the orange
// pixels in the 40x40 area that has the most, wherever that is. Those already
// there when the inducer starts are ignored, which rules out a steady warm lamp.
#pragma once

#include <algorithm>
#include <stdint.h>

class GlowFinder {
 public:
  static const uint32_t WIDTH = 640, HEIGHT = 480;
  uint32_t orange = 0;                 // in the most orange area of the latest picture
  float meanR = 0, meanG = 0, meanB = 0;
  bool ready = false;                  // enough pictures seen to judge
  bool glowing = false;

  void reset() {
    pictures = before = streak = 0;
    ready = glowing = false;
  }

  // One WIDTH x HEIGHT picture, 8-bit pixels in red, green, blue order, as the
  // board's JPEG decoder gives them.
  void measure(const uint8_t *rgb) {
    uint16_t cells[ROWS + 1][COLS + 1] = {};
    uint32_t r = 0, g = 0, b = 0;
    for (uint32_t y = 0; y < HEIGHT; y++) {
      for (uint32_t x = 0; x < WIDTH; x++, rgb += 3) {
        r += rgb[0];
        g += rgb[1];
        b += rgb[2];
        // The last test rejects the purple noise of a dim, bluish room.
        if (rgb[0] >= 16 && rgb[0] >= std::max(rgb[1], rgb[2]) + 8 && 4 * rgb[0] >= 7 * rgb[2]) {
          cells[y / CELL][x / CELL]++;
        }
      }
    }
    orange = 0;
    for (uint32_t y = 0; y < ROWS; y++) {
      for (uint32_t x = 0; x < COLS; x++) {
        uint32_t area = cells[y][x] + cells[y][x + 1] + cells[y + 1][x] + cells[y + 1][x + 1];
        orange = std::max(orange, area);
      }
    }
    meanR = (float)r / (WIDTH * HEIGHT);
    meanG = (float)g / (WIDTH * HEIGHT);
    meanB = (float)b / (WIDTH * HEIGHT);
  }

  // Call after measure() while the inducer runs.
  void judge() {
    if (pictures < 3) {
      before = std::max(before, orange);
      ready = ++pictures == 3;
      return;
    }
    bool now = orange >= before + 50;
    streak = now == glowing ? 0 : streak + 1;
    if (streak == 3) {
      glowing = now;
      streak = 0;
    }
  }

 private:
  static const uint32_t CELL = 20, ROWS = HEIGHT / CELL, COLS = WIDTH / CELL;  // areas are 2x2 cells
  uint32_t pictures = 0, before = 0, streak = 0;
};
