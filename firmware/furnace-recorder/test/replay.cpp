// Runs the detector over raw 16 kHz mono 16-bit audio on stdin and prints every
// change. The optional arguments are the thermostat's state and when it changes:
//   ffmpeg -i seg.avi -f s16le - | ./replay called 95=idle
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "../detector.h"

typedef FurnaceDetector D;

static D::Heat heatOf(const char *s) {
  return !strcmp(s, "called") ? D::HEAT_CALLED : !strcmp(s, "idle") ? D::HEAT_IDLE : D::HEAT_UNKNOWN;
}

int main(int argc, char **argv) {
  static int16_t x[3200];
  D d;
  D::Heat heat = D::HEAT_UNKNOWN;
  uint32_t seen = 0;
  for (double t = 0.2; fread(x, 2, 3200, stdin) == 3200; t += 0.2) {
    for (int i = 1; i < argc; i++) {
      const char *eq = strchr(argv[i], '=');
      if (!eq) heat = t < 0.3 ? heatOf(argv[i]) : heat;
      else if (t >= atof(argv[i]) && t < atof(argv[i]) + 0.2) heat = heatOf(eq + 1);
    }
    d.addBlock(x, 3200, heat);
    if (d.changes != seen) {
      seen = d.changes;
      printf("%7.1f s  %-16s problem=%d  level=%.1f floor=%.1f  burn=%.0f  %s\n", t, D::stageName(d.stage), d.problem,
             d.level, d.floorDb, d.lastBurnSeconds, d.lastEvent);
    }
  }
  printf("end: %s, good=%u failed=%u lost=%u problem=%d\n", D::stageName(d.stage), d.goodCycles, d.failedIgnitions,
         d.flameLosses, d.problem);
}
