// Run with make -C sim check-show SAN=1. Exercise both scan directions,
// including the first frame after every change of scratch-buffer owner.
#include <Arduino.h>
#include "config.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "fx_eyes.h"

uint32_t millis(void) { return 0; }  // only the music asks

uint8_t g_eye_side;
static uint16_t frame[466][466];

// Exercise the real pixel path, including the mirrored glass, the timeout
// after a lost release packet and a swipe to the limits of the polar map.
static bool checkContacts(const EyeRuntime& eye) {
  const uint8_t fx = eye.fx;
  const FxContacts pair{2, {{42, 74}, {208, 178}}};
  auto draw = [&](uint32_t t) {
    fx_begin_frame(fx, {t, 512, 512, 512, 256, &eye, false, t, 0, 0, 1e9f, t});
    uint32_t hash = 0;
    for (int y = 0; y < FX_SHOW_SIZE; y++) {
      fx_render_line(false, y, frame[y], y & 1);
      for (int x = 0; x < FX_SHOW_SIZE; x++) hash = hash * 31 + frame[y][x];
    }
    return hash;
  };
  // Time starts over for the second side, so drop what the first one left.
  fx_begin_frame(FX_CHROME, {0, 512, 512, 512, 256, &eye, false, 0, 0, 0, 1e9f, 0});
  fx_set_contacts(fx, {}, false, 0);
  fx_set_contacts(fx, {}, true, 0);
  const uint32_t base = draw(5230), released = draw(9000), rest = draw(16000);
  draw(5000);
  fx_set_contacts(fx, pair, true, 5010);
  draw(5020);
  if (draw(5230) == base) return false;
  if (fx == FX_PLASMA) {
    for (auto p : pair.point) {
      int x = p.x * (FX_SHOW_SIZE - 1) / 255, y = p.y * (FX_SHOW_SIZE - 1) / 255;
      if (g_eye_side == EYE_SIDE_LEFT) x = FX_SHOW_SIZE - 1 - x;
      if ((frame[y][x] & 0x7e0) < 0x400) return false;
    }
  }
  if (draw(9000) != released) return false;
  fx_set_contacts(fx, {}, true, 9000);
  for (uint8_t v : {0, 255}) {
    fx_set_contacts(fx, {1, {{v, v}}}, false, 9000);
    draw(9100 + 10 * v);
  }
  fx_set_contacts(fx, {}, false, 12000);
  const uint32_t after = draw(16000);
  if (fx != FX_DMT) return after == rest;  // nothing may stay
  // The lens closes, but the tunnel must retain the extra distance.
  if (after == rest) return false;
  auto flight = [&](uint32_t interval, uint32_t delay) {
    fx_begin_frame(FX_CHROME, {20000, 512, 512, 512, 256, &eye, false, 20000, 0, 0, 1e9f, 20000});
    draw(20010);
    fx_set_contacts(fx, {1, {{235, 83}}, 20100}, false, 20100 + delay);
    for (uint32_t t = 20100 + delay; t < 23900; t += interval) draw(t);
    draw(24000);
    // Both scan directions must agree even at full speed.
    for (int x = 0; x < FX_SHOW_SIZE; x++) {
      uint16_t line[FX_SHOW_SIZE];
      fx_render_line(true, x, line, x & 1);
      for (int y = 0; y < FX_SHOW_SIZE; y++) {
        const int dx = 2*x-319, dy = 2*y-319;
        if (dx*dx + dy*dy < 318*318 && line[y] != frame[y][x]) return 0u;
      }
    }
    fx_set_contacts(fx, {0, {}, 24100}, false, 24100 + delay);
    draw(24100 + delay);
    return draw(26000);
  };
  const uint32_t local = flight(40, 0);
  if (!local || local != flight(63, 45)) return false;

  // The left eye restarts and takes the shared clock back with it, while a
  // finger holds the right eye or just after it let go. The lens must close
  // all the same. An untouched tunnel looks identical every 30952 s, the
  // common multiple of its cycles; one that hangs only recovers by then.
  const uint32_t lap = 30952000;
  for (bool held : {false, true}) {
    fx_begin_frame(FX_CHROME, {lap, 512, 512, 512, 256, &eye, false, lap, 0, 0, 1e9f, lap});
    draw(lap + 20000);
    fx_set_contacts(fx, {1, {{235, 83}}, lap + 20100}, false, lap + 20100);
    for (uint32_t t = 20100; t < 24000; t += 40) draw(lap + t);
    if (!held) {
      fx_set_contacts(fx, {0, {}, lap + 24000}, false, lap + 24000);
      draw(lap + 24000);
      draw(lap + 24400);
    }
    draw(1000);
    if (held) {
      draw(1040);
      fx_set_contacts(fx, {0, {}, 1100}, false, 1100);
    }
    for (uint32_t t = 1100; t < 4000; t += 40) draw(t);
    const uint32_t settled = draw(4000);
    if (settled != draw(lap + 4000)) {
      fprintf(stderr, "Tunnel hangs after the clock went back, held=%d\n", held);
      return false;
    }
  }
  return true;
}

// One short pulse should give a full blink, even across a clock wrap.
static bool checkDragonBlink(const EyeRuntime& eye) {
  auto litPixels = [&](uint32_t ms, int open) {
    const FxFrame f{0xffffff80u + ms, 512, 512, 512, open, &eye, false, 0xffffff80u + ms, 0, 0, 1e9f, ms};
    fx_begin_frame(FX_DRAGON, f);
    int lit = 0;
    for (int y = 0; y < FX_DRAGON_SIZE; y++) {
      fx_render_line(false, y, frame[y]);
      for (uint16_t pixel : frame[y]) lit += pixel != 0;
    }
    return lit;
  };
  const int full = litPixels(0, 120);
  const int closing = litPixels(80, 1);
  if (!full || closing < full / 4 || closing > full * 3 / 4) return false;
  if (litPixels(160, 256) || litPixels(259, 256)) return false;
  const int opening = litPixels(390, 256);
  return opening > full / 4 && opening < full * 3 / 4 && litPixels(520, 256) > full * 3 / 4;
}

// Whatever the fingers did, afterwards the picture has to be the same as without them,
// or the two displays would drift apart. Also checks that they do something at all.
static bool checkRest(const EyeRuntime& eye) {
  auto draw = [&](uint32_t t) {
    fx_begin_frame(eye.fx, {t, 512, 512, 512, 256, &eye, false, t, 0, 0, 1e9f, t});
    uint32_t hash = 0;
    for (int x = 0; x < eye.screen_w; x++) {
      fx_render_line(true, x, frame[x], x & 1);
      for (int y = 0; y < eye.screen_h; y++) hash = hash * 31 + frame[x][y];
    }
    return hash;
  };
  uint32_t plain[2], touched[2];
  for (bool touch : {false, true}) {
    fx_begin_frame(FX_LASER, {0, 512, 512, 512, 256, &eye, false, 0, 0, 0, 1e9f, 0});
    fx_set_contacts(eye.fx, {}, true, 0);
    for (uint32_t t = 50000; t <= 80000; t += 40) {
      const float    a  = t * 0.006f;
      const uint8_t  x  = (uint8_t)(127 + 100 * cosf(a)), y = (uint8_t)(127 + 100 * sinf(a));
      const uint32_t in = t - 50000;
      FxContacts fingers{};
      if (in >= 400 && in < 2000) fingers = {1, {{x, y}}};                    // around
      if (in >= 3000 && in < 5000) fingers = {1, {{255, 0}}};                 // resting in a corner
      if (in >= 5200 && in < 6400) fingers = {2, {{x, y}, {(uint8_t)(255 - x), 90}}};
      fx_set_contacts(eye.fx, touch ? fingers : FxContacts{}, false, t);
      const uint32_t hash = draw(t);
      if (in == 1600) (touch ? touched : plain)[0] = hash;
      if (in == 30000) (touch ? touched : plain)[1] = hash;
    }
  }
  return plain[0] != touched[0] && plain[1] == touched[1];
}

int main() {
  const uint8_t order[] = {FX_PLASMA, FX_DMT, FX_STORM, FX_DRAGON, FX_CHROME};
  if (eye_gallery[EYE_GALLERY_NUM - 1].fx != FX_MUSIC) return 1;
  for (int j = 0; j < 5; j++) {
    const EyeRuntime& eye = eye_gallery[EYE_GALLERY_NUM - 2 - j];
    const int size = eye.screen_w;
    if (eye.fx != order[j] || size != eye.screen_h ||
        size != (eye.fx == FX_DRAGON ? FX_DRAGON_SIZE : FX_SHOW_SIZE)) return 1;
    for (int side = 0; side < 2; side++) {
      g_eye_side = side;
      for (uint32_t t : {0u, 119u, 240u, 471u, 1999u, 2000u, 2250u, 4900u, 6300u, 6699u, 0xffffffffu}) {
        const int16_t gaze = (t & 1) ? 1023 : 0;
        const FxFrame f{t, gaze, gaze, 1024, 256, &eye, false, t, 0, 0, 1e9f, t};
        fx_begin_frame(eye.fx, f);
        for (int y = 0; y < size; y++) fx_render_line(false, y, frame[y]);
        fx_begin_frame(eye.fx, f);
        int lit = 0;
        for (int x = size - 1; x >= 0; x--) {
          uint16_t line[466];
          fx_render_line(true, x, line);
          for (int y = 0; y < size; y++) {
            const int dx = 2*x - size + 1, dy = 2*y - size + 1;
            if (dx*dx + dy*dy >= (size-2)*(size-2)) continue;
            if (line[y] != frame[y][x]) {
              fprintf(stderr, "%s t=%u side=%d pixel (%d,%d) differs\n", eye.name, t, side, x, y);
              return 1;
            }
            lit += line[y] != 0;
          }
        }
        if (lit < size) return 1;
      }
      if (eye.fx == FX_DRAGON && !checkDragonBlink(eye)) {
        fprintf(stderr, "Dragon blink failed on side %d\n", side);
        return 1;
      }
      if (fx_tracks_fingers(eye.fx) && !checkContacts(eye)) {
        fprintf(stderr, "%s touch failed on side %d\n", eye.name, side);
        return 1;
      }
    }
    printf("%s %dx%d OK\n", eye.name, size, size);
  }
  for (unsigned e = 0; e < EYE_GALLERY_NUM; e++) {
    const EyeRuntime& eye = eye_gallery[e];
    if (!eye.fx || eye.fx == FX_DMT || !fx_tracks_fingers(eye.fx)) continue;
    for (int side = 0; side < 2; side++) {
      g_eye_side = side;
      if (!checkRest(eye)) {
        fprintf(stderr, "%s does not come to rest after a touch, side %d\n", eye.name, side);
        return 1;
      }
    }
    printf("%s rests again after a touch\n", eye.name);
  }
}
