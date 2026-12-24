// Runs the detector and the glow finder together over a recording and prints
// every change. Needs the sound and one picture per second:
//   ffmpeg -i seg.avi -f s16le sound.raw
//   ffmpeg -i seg.avi -r 1 -f rawvideo -pix_fmt rgb24 pictures.raw
//   ./glow_replay sound.raw pictures.raw
// "dark" as a third argument blanks the pictures, "blind" leaves them out, and
// "noflame" repeats the sound from just before the burners light.
#include <cstdio>
#include <cstring>
#include <vector>
#include "../detector.h"
#include "../glow.h"

typedef FurnaceDetector D;

int main(int argc, char **argv) {
  const uint32_t PIXELS = 640 * 480;
  auto is = [&](const char *s) {
    for (int i = 3; i < argc; i++)
      if (!strcmp(argv[i], s)) return true;
    return false;
  };
  std::vector<int16_t> sound;
  int16_t x[3200];
  FILE *f = fopen(argv[1], "rb"), *p = fopen(argv[2], "rb");
  while (fread(x, 2, 3200, f) == 3200) sound.insert(sound.end(), x, x + 3200);
  std::vector<uint8_t> pic(PIXELS * 3);
  D d;
  GlowFinder g;
  uint32_t seen = 0, blocks = sound.size() / 3200, cut = 0;
  bool more = true;
  for (uint32_t k = 0; k < blocks || (cut && k < cut + 500); k++) {
    // 14 s after the inducer is noticed, loop the 10 s of sound before that.
    if (is("noflame") && !cut && d.stage == D::INDUCER) cut = k + 70;
    uint32_t src = cut && k >= cut ? cut - 50 + (k - cut) % 50 : k;
    if (src >= blocks) break;
    bool igniting = d.stage == D::INDUCER || d.stage == D::NO_FLAME;
    if (!igniting) g.reset();
    if (k % 5 == 0) {
      more = more && fread(pic.data(), 1, pic.size(), p) == pic.size();
      if (is("dark") || !more) std::fill(pic.begin(), pic.end(), 0);
      g.measure(pic.data(), PIXELS);
      if (igniting) g.judge();
    }
    D::Glow glow = !igniting || is("blind") || !g.ready ? D::GLOW_UNKNOWN : g.glowing ? D::GLOW_YES : D::GLOW_NO;
    d.addBlock(&sound[src * 3200], 3200, D::HEAT_CALLED, glow);
    if (d.changes != seen) {
      seen = d.changes;
      printf("%6.1f s  %-16s glow=%d orange=%-4u problem=%d  %s\n", k * 0.2, D::stageName(d.stage), d.glowing, g.orange,
             d.problem, d.lastEvent);
    }
  }
}
