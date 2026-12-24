// Works out what the furnace is doing from its sound.
//
// Plain C++ with no Arduino code, so test/replay.cpp can run the same logic
// over recorded files. Feed it 200 ms blocks of 16 kHz audio.
//
// It follows changes in loudness between 120 and 500 Hz: the inducer lifts the
// level well above the quiet room, the burners add a roar on top, and when they
// go out the level drops even though the blower keeps running. Levels depend on
// where the board sits, so everything is relative and nothing is absolute.
//
// The ignitor's glow comes from the camera (see glow.h). It only makes the
// messages more specific; it never raises or clears a problem by itself.
#pragma once

#include <algorithm>
#include <math.h>
#include <stdint.h>

class FurnaceDetector {
 public:
  enum Stage : uint8_t { IDLE, INDUCER, BURNERS, COOLDOWN, NO_FLAME, OTHER_NOISE };
  enum Heat : uint8_t { HEAT_UNKNOWN, HEAT_IDLE, HEAT_CALLED };  // from the thermostat
  enum Glow : uint8_t { GLOW_UNKNOWN, GLOW_NO, GLOW_YES };       // from the camera

  Stage stage = IDLE;
  bool problem = false;       // stays on until the burners run properly again
  bool glowing = false;       // the ignitor, before the burners light
  const char *lastEvent = "None yet";
  uint32_t failedIgnitions = 0, flameLosses = 0, goodCycles = 0;
  float lastBurnSeconds = 0;
  float level = 0;            // dB, 120-500 Hz
  float floorDb = NAN;        // level of the quiet room
  uint32_t changes = 0;       // goes up whenever something above is worth reporting

  static const char *stageName(Stage s) {
    static const char *names[] = {"Off", "Inducer running", "Burners on", "Cooling down", "No flame", "Other noise"};
    return names[s];
  }

  void addBlock(const int16_t *x, uint32_t n, Heat heat, Glow glow = GLOW_UNKNOWN) {
    level = measure(x, n);
    now++;
    history[now % KEEP] = level;
    if (now <= 50) return;  // the first 10 s only fill the history

    float settled = quantile(0, 50, 0.5f);
    if (isnan(floorDb) || settled < floorDb) floorDb = settled;
    bool quiet = quantile(0, 10, 0.8f) < floorDb + 8;
    float t = seconds(stageStart);

    bool igniting = stage == INDUCER || stage == NO_FLAME;
    if (glowing != (igniting && glow == GLOW_YES)) {
      glowing = !glowing;
      changes++;
    }
    if (igniting) bestGlow = std::max(bestGlow, glow);

    switch (stage) {
      case IDLE:
        if (settled < floorDb + 6) floorDb += 0.001f;  // follow slow change, 0.3 dB a minute
        // Voices have gaps, a motor does not: nearly all of 4 s must be loud.
        if (quantile(0, 20, 0.05f) > floorDb + 10) {
          enter(INDUCER, 20);
          bestGlow = GLOW_UNKNOWN;
          base = NAN;
        }
        break;

      case INDUCER:
      case NO_FLAME:
      case OTHER_NOISE:
        if (quiet) {
          if (stage == INDUCER && t > 15) event("Stopped before ignition");
          enter(IDLE);
          break;
        }
        if (t < 8) break;
        if (isnan(base)) base = quantile(0, 25, 0.5f);
        if (quantile(0, 10, 0.2f) > base + 5) {
          enter(BURNERS, 10);
          burnRef = NAN;
          break;
        }
        base = quantile(10, 40, 0.5f);
        if (stage == INDUCER && t > 60 && heat != HEAT_IDLE) {
          failedIgnitions++;
          problem = true;
          enter(NO_FLAME);
          event(bestGlow == GLOW_YES  ? "Failed ignition: ignitor glowed but no flame"
                : bestGlow == GLOW_NO ? "Failed ignition: no flame and no ignitor glow seen"
                                      : "Failed ignition: inducer ran 60 s with no flame");
        } else if (stage == INDUCER && t > 120) {
          enter(OTHER_NOISE);  // the thermostat says it is not the furnace
        }
        break;

      case BURNERS: {
        if (problem && t > 120) {
          problem = false;
          changes++;
        }
        if (t < 3) break;
        if (isnan(burnRef)) burnRef = quantile(0, 10, 0.5f);
        // At first compare with the inducer alone; later with the recent roar.
        float limit = t < 16 ? base + 0.4f * (burnRef - base) : quantile(15, 50, 0.5f) - 4;
        if (!quiet && quantile(0, 10, 0.8f) >= limit) break;
        lastBurnSeconds = t - 2;
        enter(COOLDOWN, 10);
        coolLevel = NAN;
        judged = false;
        if (lastBurnSeconds < 90) lostFlame("Flame went out soon after lighting");
        break;
      }

      case COOLDOWN: {
        if (!judged && (t > 30 || quiet)) {
          if (heat == HEAT_CALLED) {
            lostFlame("Flame went out while heat was still wanted");
          } else {
            judged = true;
            goodCycles++;
            event(heat == HEAT_IDLE ? "Normal cycle" : "Normal cycle (thermostat unknown)");
          }
        }
        if (quiet) {
          enter(IDLE);
          break;
        }
        if (t < 10) break;
        float recent = quantile(10, 40, 0.5f);
        if (isnan(coolLevel) || recent < coolLevel) coolLevel = recent;
        // With no call for heat, a rise is just someone making noise.
        if (heat != HEAT_IDLE && quantile(0, 10, 0.2f) > coolLevel + 4) {
          if (!judged) lostFlame("Flame went out, then lit again");
          base = coolLevel;
          enter(BURNERS, 10);
          burnRef = NAN;
        }
        break;
      }
    }
  }

 private:
  static const uint32_t KEEP = 75;  // 15 s of blocks
  float history[KEEP] = {};
  uint32_t now = 0, stageStart = 0;
  float base = NAN, burnRef = NAN, coolLevel = NAN;
  bool judged = true;
  Glow bestGlow = GLOW_UNKNOWN;  // the most seen during this ignition

  float seconds(uint32_t since) const { return (now - since) * 0.2f; }

  void enter(Stage s, uint32_t blocksAgo = 0) {
    stage = s;
    stageStart = now - blocksAgo;
    changes++;
  }
  void event(const char *text) {
    lastEvent = text;
    changes++;
  }
  void lostFlame(const char *text) {
    judged = true;
    problem = true;
    flameLosses++;
    event(text);
  }

  // The q-quantile of `count` blocks, ending `skip` blocks ago.
  float quantile(uint32_t skip, uint32_t count, float q) const {
    float v[KEEP];
    for (uint32_t i = 0; i < count; i++) v[i] = history[(now - skip - i) % KEEP];
    uint32_t k = std::min((uint32_t)(q * count), count - 1);
    std::nth_element(v, v + k, v + count);
    return v[k];
  }

  struct Biquad {
    float b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    Biquad(float hz, bool high) {
      float w = 2 * (float)M_PI * hz / 16000, c = cosf(w), alpha = sinf(w) / 1.41421356f, a0 = 1 + alpha;
      b0 = (high ? 1 + c : 1 - c) / 2 / a0;
      b1 = (high ? -(1 + c) : 1 - c) / a0;
      b2 = b0;
      a1 = -2 * c / a0;
      a2 = (1 - alpha) / a0;
    }
    float run(float x) {
      float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };
  Biquad high{120, true}, low{500, false};

  float measure(const int16_t *x, uint32_t n) {
    float sum = 0;
    for (uint32_t i = 0; i < n; i++) {
      float y = low.run(high.run(x[i]));
      sum += y * y;
    }
    return 10 * log10f(sum / n + 1e-3f);
  }
};
