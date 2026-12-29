// Computed eye designs, see fx_eyes.h.
//
// Each design has a begin function (once per frame, may use float) and a pixel
// function (about 45,000 times per frame: integers and table lookups only).
//
// Units: x, y run from -239 to 239 in steps of 2, y points up. r is 0 in the
// center and 1024 at the edge of the glass. Angles have 4096 steps per turn,
// counterclockwise from the right.
//
// Do not let large areas flash more than three times per second: that can
// trigger seizures in people with photosensitive epilepsy.


#include <Arduino.h>
#include <math.h>

#include "eye_side.h"
#include "config.h"
#include "data/logo.h"
#include "fx_eyes.h"

// The Arduino core builds with -Os; the pixel loops need speed.
#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

static constexpr int   HALF = FX_SIZE / 2;
static constexpr float kPi  = 3.14159265f;

// --- Tables and helpers ----------------------------------------------------

struct Polar {
  uint16_t r, a;
};
static Polar    s_polar[HALF][HALF];  // first quadrant, [x][y]
static int16_t  s_sin[1024];          // * 16384
static int16_t  s_log[1024];          // ln(r + 0.05) * 1024
static uint16_t s_hue[256];           // color wheel

// Working memory of the active design.
static union {
  int8_t   sdf[2][HALF][FX_SIZE];  // the symbol on show and the next one
  uint16_t wedge[64][128];
  int16_t  field[HALF + 1][HALF + 1];
  uint8_t  label[LOGO_SIZE][LOGO_SIZE];
  uint8_t  sticker[FX_SIZE][FX_SIZE];
} s_mem;

struct Px {
  int32_t  x, y;
  uint16_t sx, sy;
  int32_t  r, a;
};

static inline int32_t isin(int32_t a) { return s_sin[(a >> 2) & 1023]; }
static inline float   fsin(float turns) {
  return s_sin[(int32_t)floorf(turns * 1024.0f) & 1023] / 16384.0f;
}
static inline float fcos(float turns) { return fsin(turns + 0.25f); }

static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}
static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static inline float smooth(float lo, float hi, float v) {
  v = clamp01((v - lo) / (hi - lo));
  return v * v * (3 - 2 * v);
}

static inline uint16_t rgb(int32_t r, int32_t g, int32_t b) {
  r = r > 255 ? 255 : r;
  g = g > 255 ? 255 : g;
  b = b > 255 ? 255 : b;
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// light: 0 .. 32
static inline uint16_t dim(uint32_t p, uint32_t light) {
  return (uint16_t)((((p & 0xF81F) * light >> 5) & 0xF81F) |
                    (((p & 0x07E0) * light >> 5) & 0x07E0));
}
static inline uint16_t mix(uint32_t p, uint32_t q, uint32_t part_q) {
  return (uint16_t)(dim(p, 32 - part_q) + dim(q, part_q));
}

struct Color {
  float r, g, b;  // 0 .. 1
};
static Color hsv(float h, float s, float v) {
  Color        c;
  float* const out[3] = {&c.r, &c.g, &c.b};
  for (int i = 0; i < 3; i++) {
    float k = h + (i == 0 ? 0.0f : i == 1 ? 2.0f / 3 : 1.0f / 3);
    k       = clamp01(fabsf((k - floorf(k)) * 6 - 3) - 1);
    *out[i] = v * (1 - s + s * k);
  }
  return c;
}
static uint16_t rgb(const Color& c) {
  return rgb((int32_t)(c.r * 255), (int32_t)(c.g * 255), (int32_t)(c.b * 255));
}

static uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  return x ^ (x >> 16);
}
static float rnd(uint32_t x) { return (hash32(x) >> 8) / 16777216.0f; }  // 0 .. 1

// Phase (0 .. 1) of something that repeats every period_ms.
static float cycle(uint32_t t, uint32_t period_ms) {
  return (float)(t % period_ms) / period_ms;
}
// Same for angles; has no jump when the clock is large.
static int32_t turn(uint32_t t, uint32_t period_ms) {
  return (int32_t)((uint64_t)(t % period_ms) * 4096 / period_ms);
}
// Wanders between 0 and 1, reaching a new random value every period_ms.
static float wander(uint32_t t, uint32_t period_ms, uint32_t salt) {
  const uint32_t n = t / period_ms;
  const float    f = smooth(0, 1, cycle(t, period_ms));
  return rnd(n * 97 + salt) * (1 - f) + rnd((n + 1) * 97 + salt) * f;
}

// Now and then a short event: progress 0 .. 1 while it runs, otherwise -1. Each
// slot has one, at a random time.
static float event(uint32_t t, uint32_t slot_ms, uint32_t length_ms, uint32_t salt) {
  const uint32_t start = (uint32_t)(rnd(t / slot_ms * 31 + salt) * (slot_ms - length_ms));
  const uint32_t in    = t % slot_ms;
  return in >= start && in < start + length_ms ? (float)(in - start) / length_ms : -1;
}

// --- Turning by touch ------------------------------------------------------
// The designs move by themselves as a function of the clock. While a finger holds the
// picture, the angle comes from the finger. After that it is the own movement plus an
// offset that starts with the momentum of the finger and always ends at whole turns: no
// state remains, so the displays agree again even if radio messages were lost.

enum SpinMode : uint8_t { SPIN_OFF, SPIN_HELD, SPIN_FREE };
static struct {
  SpinMode mode;
  bool     remote;    // the other display is touched
  uint32_t t;         // of angle; SPIN_FREE: when it was let go
  float    angle, speed;
  float    shown;     // angle in the latest frame, on this display
  uint32_t shown_t;
  bool     news;      // following: a message came after the latest frame
  float    lag;       // error at lag_t that is left over from before the message
  uint32_t lag_t;
  struct { uint32_t t; float angle; } past[8];  // for the speed
  uint8_t  past_n;
} s_sp;

static constexpr float    kMaxSpeed = 6;         // turns/s; faster looks like flicker
static constexpr uint32_t kCoastMs = 200;        // without news the picture moves on this long
static constexpr uint32_t kLostMs = 1000;        // following: the other board is gone

static float wrap(float turns) { return turns - roundf(turns); }

static float spin_held_angle(uint32_t t) {
  const int32_t age = clampi((int32_t)(t - s_sp.t), 0, kCoastMs);
  return s_sp.angle + s_sp.speed * age / 1000;
}

// Speed of the finger at its latest point: over at least 40 ms, or the fastest part of the
// last 120 ms. A flick is often only two or three points, and the first ones are slow.
static float spin_speed(bool fastest) {
  const auto& last = s_sp.past[s_sp.past_n - 1];
  float speed = 0;
  for (int end = s_sp.past_n - 1; end > 0; end--) {
    for (int i = end - 1; i >= 0; i--) {
      const uint32_t ms = s_sp.past[end].t - s_sp.past[i].t;
      if (ms < (fastest ? 15 : 40) && i > 0) continue;
      const float v = (s_sp.past[end].angle - s_sp.past[i].angle) * 1000 / (ms < 15 ? 15 : ms);
      if (fabsf(v) > fabsf(speed)) speed = v;
      break;
    }
    if (!fastest || last.t - s_sp.past[end - 1].t > 120) break;
  }
  if (fabsf(speed) < 0.06f) return 0;  // a resting finger trembles
  return min(kMaxSpeed, max(-kMaxSpeed, speed));
}

// Fast movements get more momentum than the finger had: up to 1.7 times as much.
static float spin_boost(float speed) {
  return min(kMaxSpeed, max(-kMaxSpeed, speed * (1 + 0.7f * smooth(0.6f, 2.0f, fabsf(speed)))));
}

void fx_spin_grab(uint32_t t) {
  s_sp.mode   = SPIN_HELD;
  s_sp.remote = false;
  s_sp.t      = t;
  s_sp.angle  = s_sp.shown;
  s_sp.speed  = 0;
  s_sp.past_n = 0;
  fx_spin_move(t, 0);
}

void fx_spin_move(uint32_t t, float turns) {
  if (s_sp.mode != SPIN_HELD || s_sp.remote) return;
  s_sp.angle += turns;
  s_sp.t = t;
  const int size = sizeof(s_sp.past) / sizeof(s_sp.past[0]);
  if (s_sp.past_n > 1 && s_sp.past[s_sp.past_n - 1].t - s_sp.past[s_sp.past_n - 2].t < 10) {
    s_sp.past_n--;  // close together: the new point replaces the latest one
  } else if (s_sp.past_n == size) {
    memmove(s_sp.past, s_sp.past + 1, sizeof(s_sp.past) - sizeof(s_sp.past[0]));
    s_sp.past_n--;
  }
  s_sp.past[s_sp.past_n++] = {t, s_sp.angle};
  s_sp.speed = spin_speed(false);
}

void fx_spin_release(uint32_t t, bool stop) {
  if (s_sp.mode != SPIN_HELD || s_sp.remote) return;
  s_sp.angle = spin_held_angle(t);
  // Forwards and back again: the latest direction counts.
  const float fast = spin_speed(true);
  s_sp.speed = stop ? 0 : spin_boost(fast * s_sp.speed > 0 ? fast : s_sp.speed);
  s_sp.t    = t;
  s_sp.mode = SPIN_FREE;
}

bool fx_spin_state(FxSpin* out) {
  *out = {s_sp.t, s_sp.angle, s_sp.speed, s_sp.mode == SPIN_HELD};
  return s_sp.mode != SPIN_OFF && !s_sp.remote;
}

void fx_spin_follow(const FxSpin& other) {
  if (s_sp.mode == SPIN_HELD && !s_sp.remote) return;  // our own finger wins
  if (s_sp.mode == SPIN_FREE && s_sp.remote && (int32_t)(other.t - s_sp.t) <= 0) return;  // repeated
  s_sp.mode   = other.held ? SPIN_HELD : SPIN_FREE;
  s_sp.remote = true;
  s_sp.t      = other.t;
  s_sp.angle  = other.angle;
  s_sp.speed  = other.speed;
  s_sp.news   = true;
}

// Angle at time t. own(t): the design's own movement on this display. mirrored: the
// displays turn against each other. settle: seconds per turn to find back to it. pause: if
// given, the own movement only goes on at the first pause(time) after the momentum is gone.
static float spin_target(uint32_t t, float (*own)(uint32_t), bool mirrored, float settle,
                         uint32_t (*pause)(uint32_t)) {
  float angle = own(t);
  if (s_sp.mode != SPIN_OFF) {
    const int32_t age  = (int32_t)(t - s_sp.t);
    const float   sign = mirrored && s_sp.remote ? -1 : 1;
    if (age < -1000 || age > 60000 ||  // the clock was set
        (s_sp.mode == SPIN_HELD && s_sp.remote && age > (int32_t)kLostMs)) {
      s_sp.mode = SPIN_OFF;
    } else if (s_sp.mode == SPIN_HELD) {
      angle = sign * spin_held_angle(t);
    } else {
      const float sec = max(age, (int32_t)0) / 1000.0f;
      // Relative to the own movement, so that the record does not stop first.
      const float drive = pause ? 0 : wrap(own(s_sp.t + 10) - own(s_sp.t - 10)) * 50;
      const float speed = sign * s_sp.speed - drive;
      float run = 0.6f + 0.8f * fabsf(speed);  // seconds until the momentum is gone
      float way = speed * run / 3;             // turns until then

      uint32_t from  = s_sp.t;  // the own movement goes on
      float    start = 0, rest = 0;
      if (!pause) {
        start = wrap(sign * s_sp.angle - own(from));
        rest  = -wrap(start + way);
      } else if (fabsf(speed) < 0.6f) {
        from  = pause(s_sp.t + (uint32_t)((run + 0.5f + settle / 2) * 1000));
        start = wrap(sign * s_sp.angle - own(from));
        rest  = -wrap(start + way);
      } else {
        // Roll a little shorter or longer, so that it ends exactly at a pause.
        const float dir = speed < 0 ? -1 : 1, shortest = 0.6f * way * dir;
        for (int i = 0; i < 6; i++) {
          from  = pause(from + 1);
          start = wrap(sign * s_sp.angle - own(from));
          way   = -start * dir;
          while (way < shortest) way += 1;
          run = 3 * way / fabsf(speed);
          way *= dir;
          if (run * 1000 < from - s_sp.t + 300) break;
        }
      }
      if ((int32_t)(t - from) < 0) angle = own(from);
      const float end  = rest == 0 ? run : run + 0.5f + settle * fabsf(rest);
      const float left = 1 - min(1.0f, sec / run);
      if (sec >= end && (int32_t)(t - from) >= 0) s_sp.mode = SPIN_OFF;
      else angle += start + way * (1 - left * left * left) + rest * smooth(0, end, sec);
    }
  }
  return angle;
}

// Angle to show in the frame at time t; arguments as above.
static float spin_angle(uint32_t t, float (*own)(uint32_t), bool mirrored, float settle,
                        uint32_t (*pause)(uint32_t) = nullptr) {
  if (s_sp.news) {
    s_sp.news  = false;
    s_sp.lag   = wrap(s_sp.shown - spin_target(s_sp.shown_t, own, mirrored, settle, pause));
    s_sp.lag_t = s_sp.shown_t;
  }
  float angle = spin_target(t, own, mirrored, settle, pause);
  if (s_sp.mode != SPIN_OFF && s_sp.remote) {
    // Glide over the small errors between two messages.
    angle += s_sp.lag * expf(-(float)max((int32_t)(t - s_sp.lag_t), (int32_t)0) / 60);
  }
  s_sp.shown_t = t;
  s_sp.shown = angle;
  return angle;
}

static void make_tables(void) {
  static bool done = false;
  if (done) return;
  done = true;
  for (int i = 0; i < 1024; i++) {
    s_sin[i] = (int16_t)lroundf(sinf(i * 2 * kPi / 1024) * 16384);
    s_log[i] = (int16_t)lroundf(logf(i / 1024.0f + 0.05f) * 1024);
  }
  for (int i = 0; i < 256; i++) s_hue[i] = rgb(hsv(i / 256.0f, 0.95f, 1));
  for (int x = 0; x < HALF; x++) {
    for (int y = 0; y < HALF; y++) {
      const float fx = 2 * x + 1, fy = 2 * y + 1;
      s_polar[x][y].r = (uint16_t)lroundf(sqrtf(fx * fx + fy * fy) * 1024 / FX_SIZE);
      s_polar[x][y].a = (uint16_t)lroundf(atan2f(fy, fx) * 4096 / (2 * kPi));
    }
  }
}

static inline void to_polar(int32_t x, int32_t y, int32_t* r, int32_t* a) {
  const int32_t ax = (x < 0 ? -x : x) >> 1, ay = (y < 0 ? -y : y) >> 1;
  const Polar   p  = s_polar[ax < HALF ? ax : HALF - 1][ay < HALF ? ay : HALF - 1];
  *r               = p.r;
  int32_t t        = p.a;
  if (x < 0) t = 2048 - t;
  if (y < 0) t = -t;
  *a = t & 4095;
}

static int s_side;  // -1 = left, 1 = right eye; for designs that mirror

// --- Glitch cat ------------------------------------------------------------
// A neon cat eye on a bad video connection. Mostly calm; in bursts, bands of it
// jump sideways and the color channels drift apart.

static struct {
  uint16_t fiber[1024];
  uint16_t bright[1024];  // 52 .. 256
  uint8_t  col[3][129];
  bool     ready;
  int32_t  cx, cy;
  int32_t  kx, ky;  // slit, * 2^20
  int32_t  half;    // visible half height
  bool     blink;
  int16_t  shift[FX_SIZE];
  uint8_t  split[FX_SIZE];
  uint8_t  light[FX_SIZE];
  uint8_t  mode[FX_SIZE];  // 1 = swapped channels, 2 = noise
  uint32_t noise;
  // The iris without pupil, [channel][column][row], in PSRAM. nullptr = no memory.
  uint8_t* iris;
  // Per row: y * y * ky and the row of the iris.
  int32_t  yy[FX_SIZE];
  uint8_t  iy[FX_SIZE];
} s_gl;

static inline int32_t iris_color(int32_t x, int32_t y, int ch) {
  int32_t r, a;
  to_polar(x, y, &r, &a);
  return s_gl.col[ch][r >= 1024 ? 128 : r >> 3] * s_gl.bright[(s_gl.fiber[a >> 2] + r) & 1023] >> 8;
}

// Position in the stored iris, 0 .. FX_SIZE - 1, for a coordinate as in to_polar().
static inline int iris_index(int32_t v) {
  return clampi(v < 0 ? HALF - 1 - ((-v) >> 1) : HALF + (v >> 1), 0, FX_SIZE - 1);
}

static void glitch_begin(const FxFrame& f) {
  if (!s_gl.ready) {
    s_gl.ready = true;
    for (int i = 0; i < 1024; i++) {
      s_gl.fiber[i] = (uint16_t)((i * 40 + (s_sin[(i * 13) & 1023] * 489 >> 14) +
                                  (s_sin[(i * 29 + 200) & 1023] * 230 >> 14)) & 1023);
      s_gl.bright[i] = (uint16_t)(154 + (s_sin[i] * 102 >> 14));
    }
    for (int i = 0; i <= 128; i++) {
      const float m   = smooth(0.25f, 0.85f, i / 128.0f);
      s_gl.col[0][i] = (uint8_t)(255 * (1 - m) + 15 * m);
      s_gl.col[1][i] = (uint8_t)(13 * (1 - m) + 255 * m);
      s_gl.col[2][i] = (uint8_t)(160 * (1 - m) + 195 * m);
    }
    s_gl.iris = (uint8_t*)ps_malloc(3 * FX_SIZE * FX_SIZE);
    for (int i = 0; s_gl.iris && i < 3 * FX_SIZE * FX_SIZE; i++) {
      const int col = i / FX_SIZE % FX_SIZE, row = i % FX_SIZE;
      s_gl.iris[i] = (uint8_t)iris_color(2 * col - (FX_SIZE - 1), 2 * row - (FX_SIZE - 1), i / FX_SIZE / FX_SIZE);
    }
  }
  s_gl.cx = -(f.gazeX - 512) * 28 / 512 - 8 * s_side;
  s_gl.cy = (f.gazeY - 512) * 28 / 512;
  const float w = (0.13f + 0.22f * f.pupil / 1024) * 239, h = 0.84f * 239;
  s_gl.kx    = (int32_t)(1048576.0f / (w * w));
  s_gl.ky    = (int32_t)(1048576.0f / (h * h));
  s_gl.blink = f.open < 250;
  s_gl.half  = f.open * 250 / 256;
  s_gl.noise = f.t / 40;
  for (int sy = 0; sy < FX_SIZE; sy++) {
    const int32_t y = (FX_SIZE - 1 - 2 * sy) * 7 / 8 - s_gl.cy;
    s_gl.yy[sy]     = y * y * s_gl.ky;
    s_gl.iy[sy]     = (uint8_t)iris_index(y);
  }

  const float burst = event(f.t, 3200, 750, 11);
  const uint32_t step = f.t / 85;
  int      sy     = 0;
  uint32_t band   = 0;
  while (sy < FX_SIZE) {
    const uint32_t h1   = hash32(step * 131 + band++);
    const int      rows = burst >= 0 ? 6 + (int)(h1 % 34) : FX_SIZE;
    int            shift = 0, split = 3, mode = 0;
    if (burst >= 0) {
      split = 6 + (int)((h1 >> 8) % 14);
      if (((h1 >> 12) & 3) == 0) {
        shift = (int)((h1 >> 16) % 150) - 75;
        split += 8;
        if (((h1 >> 24) & 3) == 0) mode = 1;
        else if (((h1 >> 24) & 7) == 1) mode = 2;
      }
    }
    for (int i = 0; i < rows && sy < FX_SIZE; i++, sy++) {
      s_gl.shift[sy] = (int16_t)shift;
      s_gl.split[sy] = (uint8_t)split;
      s_gl.mode[sy]  = (uint8_t)mode;
      // Scan lines, and a soft bright bar that slowly rolls down.
      const float bar = fabsf(cycle(f.t, 5200) * 1.4f - 0.2f - sy / (float)FX_SIZE);
      s_gl.light[sy]  = (uint8_t)((sy % 4 < 2 ? 200 : 140) + 55 * (1 - smooth(0, 0.09f, bar)));
    }
  }
}

static inline int32_t glitch_channel(int32_t x, int32_t y, int ch) {
  const int32_t d2   = x * x * s_gl.kx + y * y * s_gl.ky;
  const int32_t mask = (d2 - 946000) >> 10;
  if (mask <= 0) return 0;
  const int32_t c = iris_color(x, y, ch);
  return mask < 256 ? c * mask >> 8 : c;
}

static inline uint32_t glitch_noise(int sx, int sy) {
  return hash32((uint32_t)(sx / 4 * 977 + sy / 2) + s_gl.noise * 7919) & 255;
}

// One pixel at a time, for rows. glitch_column() draws the same picture faster.
static inline uint16_t glitch_px(const Px& p) {
  const int32_t ay = p.y < 0 ? -p.y : p.y;
  if (s_gl.blink) {  // blinks like an old TV being switched off
    if (ay > s_gl.half + 5) return 0;
    if (ay > s_gl.half - 5) return 0xCFFF;
  }
  const int32_t x = p.x * 7 / 8 - s_gl.cx + s_gl.shift[p.sy];
  const int32_t y = p.y * 7 / 8 - s_gl.cy;
  const int32_t k = s_gl.split[p.sy];
  if (s_gl.mode[p.sy] == 2) {
    const int32_t n = glitch_noise(p.sx, p.sy);
    return rgb(n >> 1, n >> 2, n >> 1);
  }
  int32_t r = glitch_channel(x + k, y, 0);
  int32_t g = glitch_channel(x, y, 1);
  int32_t b = glitch_channel(x - k, y, 2);
  if (s_gl.mode[p.sy] == 1) {
    const int32_t s = r;
    r = g;
    g = b >> 1;
    b = s;
  }
  const int32_t l = s_gl.light[p.sy];
  return rgb(r * l >> 8, g * l >> 8, b * l >> 8);
}

// glitch_channel() for the rows from .. to - 1 of one column, where x is constant.
static void glitch_run(int32_t x, int from, int to, int ch, uint8_t* out) {
  const uint8_t* iris = s_gl.iris + (ch * FX_SIZE + iris_index(x)) * FX_SIZE;
  const int32_t  xx   = x * x * s_gl.kx - 946000;
  for (int sy = from; sy < to; sy++) {
    const int32_t mask = (xx + s_gl.yy[sy]) >> 10;
    if (mask >= 256) out[sy] = iris[s_gl.iy[sy]];
    else out[sy] = mask <= 0 ? 0 : (uint8_t)(iris[s_gl.iy[sy]] * mask >> 8);
  }
}

template <uint16_t (*pixel)(const Px&)>
static void render_column(int sx, int from, int to, uint16_t* out);

static void glitch_column(int sx, int from, int to, uint16_t* out) {
  if (!s_gl.iris) {
    render_column<glitch_px>(sx, from, to, out);
    return;
  }
  static uint8_t rgb_[3][FX_SIZE];
  if (s_gl.blink) {
    // Rows with |y| <= half + 5; the rest is closed.
    const int hidden = clampi((FX_SIZE - 1 - (s_gl.half + 5) + 1) >> 1, 0, HALF);
    for (int sy = from; sy < to; sy++) out[sy] = 0;
    from = max(from, hidden);
    to   = min(to, FX_SIZE - hidden);
  }
  const int32_t x0 = (2 * sx - (FX_SIZE - 1)) * 7 / 8 - s_gl.cx;
  for (int sy = from; sy < to;) {
    // Rows of one band share shift, split and mode.
    int end = sy + 1;
    while (end < to && s_gl.shift[end] == s_gl.shift[sy] && s_gl.split[end] == s_gl.split[sy] &&
           s_gl.mode[end] == s_gl.mode[sy]) {
      end++;
    }
    const int mode = s_gl.mode[sy];
    if (mode == 2) {
      for (; sy < end; sy++) {
        const int32_t n = glitch_noise(sx, sy);
        out[sy]         = rgb(n >> 1, n >> 2, n >> 1);
      }
      continue;
    }
    const int32_t x = x0 + s_gl.shift[sy], k = s_gl.split[sy];
    glitch_run(x + k, sy, end, 0, rgb_[0]);
    glitch_run(x, sy, end, 1, rgb_[1]);
    glitch_run(x - k, sy, end, 2, rgb_[2]);
    const uint8_t* const r = rgb_[mode ? 1 : 0];
    const uint8_t* const g = rgb_[mode ? 2 : 1];
    const uint8_t* const b = rgb_[mode ? 0 : 2];
    for (; sy < end; sy++) {
      const uint32_t l = s_gl.light[sy];  // * 256, the packing drops the rest
      out[sy] = (uint16_t)((r[sy] * l & 0xF800) | ((g[sy] >> mode) * l >> 5 & 0x07E0) |
                           (b[sy] * l >> 11));
    }
  }
  if (s_gl.blink) {
    for (int sy = from; sy < to; sy++) {
      if (abs(FX_SIZE - 1 - 2 * sy) > s_gl.half - 5) out[sy] = 0xCFFF;
    }
  }
}

// --- Disco ball ------------------------------------------------------------
// Each mirror tile reflects one point of an imaginary club with moving spots.

static constexpr int kDiscoRows = 20, kDiscoCols = 40;
static struct {
  bool     ready;
  int8_t   row[FX_SIZE];       // -1 = joint
  int32_t  inv[FX_SIZE];       // 1 / width of the ball in this line, * 65536
  int16_t  asin_[513];         // 0 .. 1024 = quarter turn
  uint8_t  cols[kDiscoRows];
  uint16_t color[kDiscoRows][kDiscoCols];
  int32_t  rot;
} s_di;

static void disco_begin(const FxFrame& f) {
  if (!s_di.ready) {
    s_di.ready = true;
    for (int i = 0; i <= 512; i++) s_di.asin_[i] = (int16_t)lroundf(asinf(i / 512.0f) * 2048 / kPi);
    for (int sy = 0; sy < FX_SIZE; sy++) {
      const float y   = (239 - 2 * sy) / 240.0f;
      const float pos = (asinf(y) / kPi + 0.5f) * kDiscoRows;
      const float in  = pos - floorf(pos);
      s_di.row[sy]    = in < 0.06f || in > 0.94f ? -1 : (int8_t)pos;
      s_di.inv[sy]    = (int32_t)(65536 / sqrtf(1 - y * y) / 240 * 512);
    }
    for (int i = 0; i < kDiscoRows; i++) {
      s_di.cols[i] = (uint8_t)max(5L, lroundf(kDiscoCols * cosf(((i + 0.5f) / kDiscoRows - 0.5f) * kPi)));
    }
  }
  s_di.rot = turn(f.t, 15000) * -s_side;

  static constexpr int kSpots = 9;
  Color spot[kSpots];
  float dir[kSpots][3];
  for (int i = 0; i < kSpots; i++) {
    const float az = fsin(cycle(f.t, 7000 + 1700 * i) + i * 0.37f) * 0.36f;
    const float el = fsin(cycle(f.t, 9100 + 1300 * i) + i * 0.61f) * 0.23f;
    dir[i][0]      = fsin(az) * fcos(el);
    dir[i][1]      = fsin(el);
    dir[i][2]      = fcos(az) * fcos(el);
    spot[i]        = i % 4 == 0 ? Color{1.6f, 1.6f, 1.6f}
                            : hsv(i * 0.381f + cycle(f.t, 31000), 0.85f, 1.8f);
  }
  const Color room = hsv(cycle(f.t, 23000), 0.7f, 1);
  for (int i = 0; i < kDiscoRows; i++) {
    const float lat = ((i + 0.5f) / kDiscoRows - 0.5f) / 2;  // turns
    for (int j = 0; j < s_di.cols[i]; j++) {
      const uint32_t h  = hash32(i * 64 + j + 5);
      // Tiles are never glued on perfectly straight.
      const float lo = (j + 0.5f) / s_di.cols[i] - s_di.rot / 4096.0f + ((h & 255) / 255.0f - 0.5f) * 0.05f;
      const float la = lat + (((h >> 8) & 255) / 255.0f - 0.5f) * 0.05f;
      const float nx = fsin(lo) * fcos(la), ny = fsin(la), nz = fcos(lo) * fcos(la);
      if (nz < -0.25f) {
        s_di.color[i][j] = 0;
        continue;
      }
      const float rx = 2 * nz * nx, ry = 2 * nz * ny, rz = 2 * nz * nz - 1;
      const float amb = 0.09f + 0.24f * clamp01(ry * 0.7f + 0.4f) + 0.22f * (h >> 24) / 255.0f;
      Color c = {amb * (0.45f + 0.55f * room.r), amb * (0.45f + 0.55f * room.g), amb * (0.45f + 0.55f * room.b)};
      for (int s = 0; s < kSpots; s++) {
        float v = rx * dir[s][0] + ry * dir[s][1] + rz * dir[s][2];
        if (v < 0.86f) continue;
        v = (v - 0.86f) * 7.1f;
        v = v * v * v;
        c.r += spot[s].r * v;
        c.g += spot[s].g * v;
        c.b += spot[s].b * v;
      }
      s_di.color[i][j] = rgb(c);
    }
  }
}

static inline uint16_t disco_px(const Px& p) {
  const int row = s_di.row[p.sy];
  if (row < 0) return 0x0841;
  const int32_t ax  = p.x < 0 ? -p.x : p.x;
  const int32_t s   = ax * s_di.inv[p.sy] >> 16;
  int32_t       lon = s_di.asin_[s > 512 ? 512 : s];
  if (p.x < 0) lon = -lon;
  const int32_t c  = ((lon + s_di.rot) & 4095) * s_di.cols[row];
  const int32_t in = c & 4095;
  if (in < 260 || in > 3836) return 0x0841;
  return s_di.color[row][c >> 12];
}

// --- Laser -----------------------------------------------------------------
// A fan of beams that opens, closes and turns. Where all meet it gets white.

static constexpr int kBeams = 5;
static struct {
  uint8_t glow[256];
  bool    ready;
  int32_t sn[kBeams], cs[kBeams];
  int32_t r[kBeams], g[kBeams], b[kBeams];
} s_la;

static void laser_begin(const FxFrame& f) {
  if (!s_la.ready) {
    s_la.ready = true;
    for (int i = 0; i < 256; i++) {
      const float d = i / 239.0f;
      s_la.glow[i]  = (uint8_t)(255 * clamp01(1 - smooth(0.014f, 0.045f, d) + 0.30f * expf(-d * 13)));
    }
  }
  const float fan  = fsin(cycle(f.t, 6100)) * (0.35f + 0.65f * wander(f.t, 4000, 3)) / kBeams;
  const float base = cycle(f.t, 19000) + 0.14f * fsin(cycle(f.t, 3700));
  for (int i = 0; i < kBeams; i++) {
    const float a = s_side * (base + fan * 0.5f * (i - kBeams / 2));
    s_la.sn[i]    = (int32_t)(fsin(a) * 16384);
    s_la.cs[i]    = (int32_t)(fcos(a) * 16384);
    const Color c = hsv(i / (float)kBeams + cycle(f.t, 27000), 0.95f, 235);
    s_la.r[i]     = (int32_t)c.r;
    s_la.g[i]     = (int32_t)c.g;
    s_la.b[i]     = (int32_t)c.b;
  }
}

static inline uint16_t laser_px(const Px& p) {
  int32_t r = 0, g = 0, b = 0;
  for (int i = 0; i < kBeams; i++) {
    int32_t d = (p.x * s_la.sn[i] - p.y * s_la.cs[i]) >> 14;
    if (d < 0) d = -d;
    const int32_t l = s_la.glow[d];
    r += l * s_la.r[i];
    g += l * s_la.g[i];
    b += l * s_la.b[i];
  }
  const int32_t core = p.r < 130 ? (130 - p.r) * 4 : 0;
  return rgb((r >> 8) + core, (g >> 8) + core, (b >> 8) + core);
}

// --- Tunnel ----------------------------------------------------------------
// Flight through colored frames whose shape changes: triangle, square, circle, ...

static struct {
  int16_t shape[1024];  // distance factor per direction, * 16384
  int32_t rot, twist, fly;
  uint8_t hue;
} s_tu;

static float polygon(int n, int i) {  // i: 0 .. 1023 around the circle
  if (n == 0) return 1;
  const float p = i * n / 1024.0f;
  return fcos((p - floorf(p) - 0.5f) / n);
}

static void tunnel_begin(const FxFrame& f) {
  static const uint8_t shapes[] = {4, 0, 3, 6, 5, 0};
  const uint32_t n = f.t / 5000;
  const int   from = shapes[n % sizeof(shapes)], to = shapes[(n + 1) % sizeof(shapes)];
  const float m    = smooth(0.55f, 1, cycle(f.t, 5000));
  for (int i = 0; i < 1024; i++) {
    s_tu.shape[i] = (int16_t)(16383 * (polygon(from, i) * (1 - m) + polygon(to, i) * m));
  }
  s_tu.rot   = s_side * turn(f.t, 13000);
  s_tu.twist = (int32_t)(s_side * 330 * fsin(cycle(f.t, 17000)));
  // The colors repeat after 8 frames, so the clock may wrap there.
  s_tu.fly = (int32_t)((uint64_t)(f.t % 4400) * 8192 / 4400);
  s_tu.hue = (uint8_t)(turn(f.t, 21000) >> 4);
}

static inline uint16_t tunnel_px(const Px& p) {
  const int32_t lr = s_log[p.r];
  const int32_t a  = p.a + s_tu.rot + (lr * s_tu.twist >> 10);
  const int32_t d  = p.r * s_tu.shape[(a >> 2) & 1023] >> 14;
  const int32_t z  = s_log[d] * 2 - s_tu.fly;  // 1024 per frame
  const int32_t in = z & 1023;
  int32_t light = in < 128 ? in >> 2 : (in < 560 ? 32 : (in < 624 ? (624 - in) >> 1 : 0));
  if (light == 0) return 0;
  if (d < 300) light = light * d / 300;
  return dim(s_hue[(uint8_t)((z >> 10) * 32 + s_tu.hue)], light);
}

// --- Hypno spiral ----------------------------------------------------------
// Both eyes turn against each other, slow down and change direction.

static struct {
  int32_t  phase, wave;
  uint16_t arm[129];
  uint16_t dark;
  int32_t  core;
} s_hy;

static void hypno_begin(const FxFrame& f) {
  s_hy.phase = (int32_t)(4096 * (cycle(f.t, 1500) + 2.6f * fsin(cycle(f.t, 21000))));
  s_hy.wave  = turn(f.t, 2300);
  const float h = cycle(f.t, 26000);
  for (int i = 0; i <= 128; i++) s_hy.arm[i] = rgb(hsv(h + i * 0.0022f, 0.97f, 1));
  s_hy.dark = rgb(hsv(h + 0.5f, 1, 0.13f));
  s_hy.core = 60 + (int32_t)(18 * fsin(cycle(f.t, 1150)));
}

static inline uint16_t hypno_px(const Px& p) {
  if (p.r < s_hy.core) return 0xFFFF;
  const int32_t bulge = isin(p.r * 5 - s_hy.wave) >> 6;
  const int32_t ph    = (p.a * 2 * s_side + s_log[p.r] * 6 - s_hy.phase + bulge) & 4095;
  // Soft edges, about two pixels wide in the outer half.
  int32_t m = ph < 2048 ? ph : 4096 - ph;  // 0 .. 2048
  m         = clampi((m - 1024 + 64) >> 2, 0, 32);
  return mix(s_hy.dark, s_hy.arm[p.r >> 3], m);
}

// --- Grin ------------------------------------------------------------------
// A Cheshire cat mouth with fangs. The fur stripes fade away until only the grin
// is left; now and then it laughs.

static struct {
  int16_t  up[FX_SIZE], lo[FX_SIZE], cutU[FX_SIZE], cutL[FX_SIZE], bow[FX_SIZE];
  uint8_t  side[FX_SIZE];  // light on the tooth: 0 = gap between teeth .. 32
  uint16_t lip, fur, mouth;
  int32_t  furLight, scroll;
} s_gr;

static void grin_begin(const FxFrame& f) {
  const float laugh = event(f.t, 8000, 2000, 71);
  float       open  = 0.10f + 0.10f * fsin(cycle(f.t, 3400));
  float       gape  = 0;
  if (laugh >= 0) {
    const float env = smooth(0, 0.12f, laugh) * (1 - smooth(0.85f, 1, laugh));
    gape = env * (0.55f + 0.45f * fsin(laugh * 5 - 0.25f));
    open += env * 0.55f;
  }
  for (int sx = 0; sx < FX_SIZE; sx++) {
    const float x  = (2 * sx - 239) / 239.0f, x2 = x * x;
    const float up = 0.75f * x2 - 0.16f + 0.10f * open;
    const float lo = 1.25f * x2 - 0.58f - 0.34f * open;
    const float half = gape * 0.17f * max(0.0f, 1 - x2 * 1.5f);
    // Teeth get narrower towards the corners of the mouth.
    const float q    = asinf(clampi((int)(x * 1000), -999, 999) / 1000.0f) * 4.6f;
    const float in   = q - floorf(q + 0.5f);  // -0.5 .. 0.5
    const int   n    = (int)fabsf(floorf(q + 0.5f));
    const float fang = n == 2 ? 0.17f * (1 - 2 * fabsf(in)) : 0;
    const float mid  = up * 0.52f + lo * 0.48f;
    s_gr.up[sx]   = (int16_t)(up * 239);
    s_gr.lo[sx]   = (int16_t)(lo * 239);
    s_gr.cutU[sx] = (int16_t)((mid + half - fang) * 239);
    s_gr.cutL[sx] = (int16_t)((mid - half - fang * (gape > 0.02f ? 0 : 1)) * 239);
    s_gr.bow[sx]  = (int16_t)(0.75f * x2 * 239);
    s_gr.side[sx] = (uint8_t)(32 * smooth(0.5f, 0.40f, fabsf(in)));
  }
  s_gr.lip      = rgb(hsv(0.86f + 0.06f * fsin(cycle(f.t, 9000)), 0.92f, 1));
  s_gr.fur      = rgb(hsv(0.79f, 0.85f, 0.80f));
  s_gr.mouth    = rgb(70, 0, 25);
  s_gr.furLight = (int32_t)(32 * smooth(-0.5f, 0.35f, fsin(cycle(f.t, 16000) + 0.2f)));
  s_gr.scroll   = turn(f.t, 5000) * 160 / 4096;
}

static inline uint16_t grin_px(const Px& p) {
  const int32_t up = s_gr.up[p.sx], lo = s_gr.lo[p.sx];
  if (p.y < up && p.y > lo) {
    const int32_t cu = s_gr.cutU[p.sx], cl = s_gr.cutL[p.sx];
    int32_t d;  // distance to the biting edge
    if (p.y > cu) d = p.y - cu;
    else if (p.y < cl) d = cl - p.y;
    else return s_gr.mouth;
    int32_t gum = p.y > cu ? up - p.y : p.y - lo;
    int32_t l   = s_gr.side[p.sx];
    if (d < 5) l = l * d / 5;
    if (gum < 24) l = l * (gum + 24) / 48;
    return dim(0xFFDB, l);
  }
  const int32_t out = p.y >= up ? p.y - up : lo - p.y;
  if (out < 16) return dim(s_gr.lip, 32 - out);
  if (out < 26) return 0;
  // Stripes, 160 units apart.
  const int32_t s = (uint32_t)(p.y - s_gr.bow[p.sx] + 1600 - s_gr.scroll) % 160;
  const int32_t e = s < 80 ? s : 160 - s;
  return dim(s_gr.fur, clampi((e - 38) * 8, 0, 32) * s_gr.furLight >> 5);
}

// --- Symbols ---------------------------------------------------------------
// Heart, X, star, smiley. Changes by flipping over like a coin.

static struct {
  int      loaded;    // symbol in s_mem.sdf[show]
  int      show;
  int      next;      // symbol in the other one ...
  int      next_cols; // ... and how many of its columns are done
  int32_t  ix, iy;  // 1 / size, * 1024
  uint16_t color;
  int32_t  ripple;
} s_sy = {-1, 0, -1, 0, 0, 0, 0, 0};

static float symbol_distance(int n, float x, float y) {  // x >= 0; < 0 is inside
  const float l = sqrtf(x * x + y * y);
  if (n == 0) {
    float hx = x * 1.12f, hy = y * 1.12f + 0.10f - hx * 0.62f;
    return sqrtf(hx * hx * 0.81f + hy * hy) - 0.64f;
  }
  if (n == 1) {
    const float u = fabsf(x + y) * 0.7071f, v = fabsf(x - y) * 0.7071f;
    return max(min(u, v) - 0.19f, max(u, v) - 0.88f);
  }
  if (n == 2) {
    float a = atan2f(y, x) - kPi / 2;
    const float k = 2 * kPi / 5;
    a = fabsf(a - k * floorf(a / k + 0.5f));
    return (l * (cosf(a) + 1.25f * sinf(a)) - 0.92f) * 0.62f;
  }
  const float ex   = (x - 0.28f) * 1.7f, ey = y - 0.25f;
  const float eye  = sqrtf(ex * ex + ey * ey) - 0.18f;
  const float smile = max(fabsf(l - 0.55f) - 0.055f, y + 0.08f);
  return max(l - 0.86f, -min(eye, smile));
}

// Computes up to `count` more columns of symbol n into the buffer that is not on show.
static void symbols_prepare(int n, int count) {
  if (s_sy.next != n) {
    s_sy.next      = n;
    s_sy.next_cols = 0;
  }
  for (; count > 0 && s_sy.next_cols < HALF; count--, s_sy.next_cols++) {
    int8_t* out = s_mem.sdf[!s_sy.show][s_sy.next_cols];
    for (int sy = 0; sy < FX_SIZE; sy++) {
      const float d = symbol_distance(n, (2 * s_sy.next_cols + 1) / 239.0f, (239 - 2 * sy) / 239.0f);
      out[sy]       = (int8_t)clampi(lroundf(d * 200), -127, 127);
    }
  }
}

static void symbols_begin(const FxFrame& f) {
  static const uint16_t colors[] = {0xF80B, 0x1F1F, 0xFBC1, 0xFF20};
  const uint32_t slot = 3200;
  const float    in   = cycle(f.t, slot);
  // One flip per slot: the picture changes while it is edge-on.
  const float flip = smooth(0.80f, 1, in);
  const int   n    = (int)((f.t / slot + (flip >= 0.5f ? 1 : 0)) % 4);
  if (s_sy.loaded != n) {
    symbols_prepare(n, HALF);  // usually done already
    s_sy.show   = !s_sy.show;
    s_sy.loaded = n;
  }
  symbols_prepare((n + 1) % 4, 4);  // a few columns per frame, so that no frame is slow
  const float pulse = 0.86f + 0.06f * fsin(cycle(f.t, 1600));
  const float wide  = max(0.03f, fabsf(fcos(flip * 0.5f)));
  s_sy.ix     = (int32_t)(1024 / (pulse * wide));
  s_sy.iy     = (int32_t)(1024 / pulse);
  s_sy.color  = colors[n];
  s_sy.ripple = turn(f.t, 1800) * 40 / 4096;
}

static inline uint16_t symbols_px(const Px& p) {
  const int32_t ax = (p.x < 0 ? -p.x : p.x) * s_sy.ix >> 11;
  const int32_t sy = HALF - ((p.y * s_sy.iy + 1024) >> 11);
  const int32_t d  = s_mem.sdf[s_sy.show][ax < HALF ? ax : HALF - 1][clampi(sy, 0, FX_SIZE - 1)];
  if (d <= -2) return s_sy.color;
  if (d < 3) return dim(s_sy.color, (3 - d) * 6);
  // Rings running outwards.
  const int32_t s = (uint32_t)(d - s_sy.ripple + 400) % 40;
  return s < 20 ? dim(s_sy.color, 11 - (d >> 4)) : 0;
}

// --- Kaleidoscope ----------------------------------------------------------
// Only one of twelve mirrored wedges is computed, the rest are reflections.

static struct {
  uint8_t wedge[1024];
  bool    ready;
  int32_t rot;
} s_ka;

static void kaleido_begin(const FxFrame& f) {
  if (!s_ka.ready) {
    s_ka.ready = true;
    for (int i = 0; i < 1024; i++) {
      const float p = i * 6 / 1024.0f;
      s_ka.wedge[i] = (uint8_t)min(63.0f, fabsf((p - floorf(p)) * 2 - 1) * 64);
    }
  }
  s_ka.rot = s_side * turn(f.t, 29000);

  const float ox = 0.42f + 0.13f * fsin(cycle(f.t, 17000));
  const float oy = 0.24f + 0.09f * fsin(cycle(f.t, 11300));
  const float cs = fcos(cycle(f.t, 53000)), sn = fsin(cycle(f.t, 53000));
  const float flow = cycle(f.t, 2600), hue = cycle(f.t, 14000);
  uint16_t palette[256];
  for (int i = 0; i < 256; i++) palette[i] = rgb(hsv(hue + i / 256.0f, 0.92f, 1));
  for (int i = 0; i < 64; i++) {
    const float a = (i + 0.5f) / 64 / 12, ca = fcos(a), sa = fsin(a);
    for (int j = 0; j < 128; j++) {
      const float r = (j + 0.5f) / 128 * 0.68f;
      float       x = ca * r, y = sa * r;
      for (int k = 0; k < 4; k++) {
        x = fabsf(x) * 1.45f - ox;
        y = fabsf(y) * 1.45f - oy;
        const float nx = cs * x - sn * y;
        y              = sn * x + cs * y;
        x              = nx;
      }
      const float l = sqrtf(x * x + y * y);
      const float w = 0.5f + 0.5f * fsin(l * 1.43f - flow);
      s_mem.wedge[i][j] = dim(palette[(int)(l * 200 + r * 190) & 255], (uint32_t)(3 + 29 * w * w));
    }
  }
}

static inline uint16_t kaleido_px(const Px& p) {
  return s_mem.wedge[s_ka.wedge[((p.a + s_ka.rot) >> 2) & 1023]][p.r >> 3];
}

// --- Glitter foil ----------------------------------------------------------
// Used by the record and the sticker. Every flake has one of 256 random tilts,
// which decides when it lights up.

static struct {
  bool     ready;
  uint8_t  flake[64][64];
  uint8_t  shift[64];  // per row of flakes, so that they do not line up
  uint16_t foil[256], grin[256];
} s_gt;

// angle: of the foil towards the light, in turns
static void glitter_begin(float angle, uint32_t t) {
  if (!s_gt.ready) {
    s_gt.ready = true;
    for (int i = 0; i < 64; i++) {
      s_gt.shift[i] = (uint8_t)hash32(i + 70);
      for (int j = 0; j < 64; j++) s_gt.flake[i][j] = (uint8_t)hash32(i * 64 + j + 5000);
    }
  }
  const float drift = cycle(t, 11000);
  for (int i = 0; i < 256; i++) {
    const uint32_t h = hash32(i + 900);
    const float tilt = (h & 255) / 256.0f, hue = ((h >> 8) & 255) / 256.0f, gray = ((h >> 16) & 255) / 256.0f;
    // Lights up twice per turn; the drift lets it twinkle even without a turn.
    float p = tilt + angle * 2 + drift;
    p       = fabsf(p - floorf(p) - 0.5f) * 2;      // 1 = facing the light
    const float glint = smooth(0.86f, 0.97f, p);
    // The color runs through the rainbow while the flake passes the light.
    const Color lit  = hsv(hue + p * 1.5f, 0.70f - 0.45f * glint * (gray > 0.7f), 1);
    const auto  shade = [&](float base, float saturation, float contrast) {
      const Color dull = hsv(0.45f + 0.35f * hue + 0.15f * p, saturation, 1);
      const float d    = base * (1 + contrast * (gray - 0.5f)) * (1 - glint);
      return rgb(Color{d * dull.r + glint * lit.r, d * dull.g + glint * lit.g, d * dull.b + glint * lit.b});
    };
    s_gt.foil[i] = shade(0.34f, 0.35f, 1);
    // Brighter and calmer: the smile and its teeth have to be seen from afar.
    s_gt.grin[i] = shade(0.82f, 0.20f, 0.4f);
  }
}

// --- Vinyl record ----------------------------------------------------------
// Turns at 33 rpm and can be scratched. The label is the Grinsekatze sticker: the logo (data/logo.h, made by
// tools/make_logo.py) on glitter foil. Every few seconds someone scratches.

static struct {
  uint8_t  groove[1024];
  bool     ready;
  uint16_t sheen[1024];
  uint16_t rim;
  int32_t  sn, cs;
  bool     quiet;        // no scratching by itself
  bool     label_ready;  // s_mem.label: a copy of the logo, flash is slower
} s_vi;

enum LogoMaterial { LOGO_FOIL, LOGO_FUR, LOGO_EAR, LOGO_EYE, LOGO_GRIN };
static constexpr uint16_t kLogoFur = 0xB29F, kLogoEar = 0xFA9E, kLogoEye = 0xF749;
static constexpr int kLogoHalf = LOGO_SIZE / 2;
static constexpr int kLabelR   = kLogoHalf * 1024 / FX_SIZE;  // as Px::r

static float vinyl_own(uint32_t t) { return cycle(t, 1800); }

static void vinyl_begin(const FxFrame& f) {
  if (!s_vi.ready) {
    s_vi.ready = true;
    for (int r = 0; r < 1024; r++) {
      float g = 0.62f + 0.38f * sinf(r * 0.30f);
      for (int gap : {590, 710, 850}) {  // between the tracks
        if (abs(r - gap) < 9) g = 0.12f;
      }
      s_vi.groove[r] = (uint8_t)(32 * g);
    }
  }
  if (!s_vi.label_ready) {
    s_vi.label_ready = true;
    memcpy(s_mem.label, logo_label, sizeof(s_mem.label));
  }
  // 20 s per turn: finding back to the clock is only a slightly wrong speed.
  float angle = spin_angle(f.t, vinyl_own, false, 20);

  const float scratch = event(f.t, 9000, 2600, 23);
  // Not while the record is turned by hand, and not from the middle of a scratch.
  if (s_sp.mode != SPIN_OFF) s_vi.quiet = true;
  else if (scratch < 0) s_vi.quiet = false;
  if (scratch >= 0 && !s_vi.quiet) {
    const float env = smooth(0, 0.15f, scratch) * (1 - smooth(0.8f, 1, scratch));
    angle += env * 0.17f * fsin(scratch * 6);
    s_sp.shown = angle;
  }
  glitter_begin(angle, f.t);
  s_vi.sn = (int32_t)(fsin(angle) * 16384);  // clockwise
  s_vi.cs = (int32_t)(fcos(angle) * 16384);

  const float hue = cycle(f.t, 24000), sway = 0.012f * fsin(angle * 2);
  for (int i = 0; i < 1024; i++) {
    const float a = i / 1024.0f + sway;
    float s = fabsf(fcos(a - 0.12f));
    s = s * s; s = s * s; s = s * s * s;
    float u = fabsf(fcos(a + 0.17f));
    u = u * u; u = u * u; u = u * u * u * u;
    const float l = 0.12f + 0.88f * s + 0.55f * u;
    s_vi.sheen[i] = rgb(hsv(hue + 0.9f * a + 0.3f * u, 0.65f, min(1.0f, l)));
  }
  s_vi.rim   = rgb(hsv(hue + 0.45f, 0.9f, 0.8f));
}

static inline uint16_t vinyl_px(const Px& p) {
  if (p.r >= kLabelR) {
    if (p.r > 990) return s_vi.rim;
    return dim(s_vi.sheen[p.a >> 2], s_vi.groove[p.r]);
  }
  if (p.r > kLabelR - 12) return 0;
  const int32_t u = ((p.x * s_vi.cs - p.y * s_vi.sn) >> 14) + kLogoHalf;
  const int32_t v = ((p.x * s_vi.sn + p.y * s_vi.cs) >> 14) + kLogoHalf;
  const uint32_t t = s_mem.label[v][u];
  uint16_t c;
  switch (t >> 5) {
    case LOGO_FUR: c = kLogoFur; break;
    case LOGO_EAR: c = kLogoEar; break;
    case LOGO_EYE: c = kLogoEye; break;
    default: {
      const int     row   = v >> 2;
      const uint8_t flake = s_gt.flake[row][(u + (s_gt.shift[row] & 3)) >> 2];
      c = (t >> 5) == LOGO_GRIN ? s_gt.grin[flake] : s_gt.foil[flake];
    }
  }
  return dim(c, 32 - (t & 31));
}

// --- Acid plasma -----------------------------------------------------------
// The flow is smooth, so it is computed at half resolution and interpolated;
// the sharp color edges are applied afterwards, per pixel.

static struct {
  uint16_t palette[1024];
  bool     ready;
} s_ac;

static void acid_begin(const FxFrame& f) {
  if (!s_ac.ready) {
    s_ac.ready = true;
    for (int i = 0; i < 1024; i++) {
      const float k = 0.5f + 0.5f * fsin(i / 1024.0f);
      const float g = smooth(0.28f, 0.52f, k), m = smooth(0.66f, 0.86f, k);
      Color c = {0.06f * (1 - g) + 0.55f * g, g, 0.22f * (1 - g)};
      c.r = c.r * (1 - m) + m;
      c.g = c.g * (1 - m) + 0.10f * m;
      c.b = c.b * (1 - m) + 0.70f * m;
      s_ac.palette[i] = rgb(c);
    }
  }
  // Integers: 65536 = 1.0, table angles have 1024 steps per turn.
  int32_t px[4], py[4];
  for (int i = 0; i < 4; i++) {
    px[i] = (int32_t)((cycle(f.t, 9000 + 1400 * i) + 0.159f * (i + 1)) * 1024);
    py[i] = (int32_t)((cycle(f.t, 13000 - 1100 * i) + (s_side > 0 ? 0.5f : 0)) * 1024) + 256;
  }
  static const int32_t amp[4]  = {36045, 18022, 11993, 9011};  // 0.55 / (k + 1)
  static const int32_t freq[4] = {1304, 2608, 3911, 5215};     // (k + 1) / pi * 4096
  const int32_t drift = (int32_t)(cycle(f.t, 8000) * 1024);
  for (int i = 0; i <= HALF; i++) {
    const int32_t cx = i * 2 - HALF;
    for (int j = 0; j <= HALF; j++) {
      const int32_t cy = HALF - j * 2;
      if (cx * cx + cy * cy > HALF * HALF * 27 / 25) continue;
      int32_t x = cx * (65536 * 3 / 2 / HALF), y = cy * (65536 * 3 / 2 / HALF);
      for (int k = 0; k < 4; k++) {
        x += amp[k] * s_sin[((y * freq[k] >> 18) + px[k]) & 1023] >> 14;
        y += amp[k] * s_sin[((x * freq[k] >> 18) + py[k]) & 1023] >> 14;
      }
      s_mem.field[i][j] = (int16_t)(((x * 983 + y * 655) >> 17) + drift);
    }
  }
}

static inline uint16_t acid_px(const Px& p) {
  const int       i = p.sx >> 1, j = p.sy >> 1;
  const int32_t   a = s_mem.field[i][j], b = s_mem.field[i][j + (p.sy & 1)];
  const int32_t   c = s_mem.field[i + (p.sx & 1)][j], d = s_mem.field[i + (p.sx & 1)][j + (p.sy & 1)];
  return s_ac.palette[((a + b + c + d) >> 2) & 1023];
}

// --- Sticker ---------------------------------------------------------------
// The whole logo on glitter foil, or on black with only the grin glittering. It turns up
// to about three times to either side, stops upright, sideways, upside down or anywhere,
// winks once and goes on. The pupils follow the shared gaze, the lids blink, and stars
// flare up on the glitter. It can be turned by touch.

static struct {
  bool    ready;          // s_mem.sticker, top and bottom
  uint8_t top[FX_SIZE], bottom[FX_SIZE];  // of the eye in this column; top 255 = no eye
  int16_t lid[FX_SIZE];   // lower edge of the upper lid, 1/16 pixels from the top
  uint8_t cell[FX_SIZE];  // pixel -> flake
  // Per eye, 1/16 pixels: pupil and glint.
  int32_t px[2], py, kx, ky, gx[2], gy;
  int32_t star_x, star_y, star;  // position on the display in pixels; size, 0 = none
  int32_t sn, cs;
  uint8_t root[64];       // sqrt * 16
} s_st;

// Everything about stop number n is random, but the same on both displays.
static uint32_t sticker_stop_time(uint32_t n) {
  return n * 5400 + (n ? (uint32_t)(rnd(n * 8 + 1) * 2400) : 0);
}
static float sticker_stop_angle(uint32_t n) {  // turns
  const float kind = rnd(n * 8 + 2);
  if (kind < 0.35f) return 0;                        // upright
  if (kind < 0.55f) return 0.5f;                     // upside down
  if (kind < 0.75f) return kind < 0.65f ? 0.25f : 0.75f;  // sideways
  return rnd(n * 8 + 3);
}

struct StickerPose {
  float turns;    // > 0: to the left
  float shut;     // winking eye: 0 = open, 1 = closed
  bool  other;    // which one winks
};
static StickerPose sticker_pose(uint32_t t) {
  uint32_t n = t / 5400;
  if (t < sticker_stop_time(n)) n--;
  const uint32_t in   = t - sticker_stop_time(n);
  const uint32_t len  = sticker_stop_time(n + 1) - sticker_stop_time(n);  // 3.0 .. 7.8 s
  const uint32_t rest = 1400;
  const float    from = sticker_stop_angle(n), dir = rnd(n * 8 + 4) < 0.5f ? -1 : 1;

  float way = (sticker_stop_angle(n + 1) - from) * dir;
  way -= floorf(way);
  // Whole turns on top, as many as the time allows.
  way += min(3.0f, floorf(rnd(n * 8 + 5) * ((len - rest) * 0.00065f + 0.7f)));
  if (way < 0.2f) way += 1;

  StickerPose p;
  p.turns = from + dir * way * smooth(rest, len, in);
  p.shut  = smooth(400, 550, in) * (1 - smooth(950, 1150, in));
  p.other = rnd(n * 8 + 6) < 0.5f;
  return p;
}

// The two displays mirror each other.
static float sticker_own(uint32_t t) { return sticker_pose(t).turns * s_side; }

static uint32_t sticker_next_stop(uint32_t t) {
  uint32_t n = t / 5400;
  while (sticker_stop_time(n) < t) n++;
  return sticker_stop_time(n);
}

static void sticker_begin(const FxFrame& f, bool black) {
  if (!s_st.ready) {
    s_st.ready = true;
    static_assert(LOGO_STICKER_SIZE == FX_SIZE, "tools/make_logo.py: STICKER_SIZE");
    memset(s_st.top, 255, sizeof(s_st.top));
    for (int sy = 0; sy < FX_SIZE; sy++) {
      memcpy(s_mem.sticker[sy], logo_sticker[FX_SIZE - 1 - sy], FX_SIZE);
      s_st.cell[sy] = (uint8_t)(sy / 3);
      for (int sx = 0; sx < FX_SIZE; sx++) {
        if (s_mem.sticker[sy][sx] >> 5 != LOGO_EYE) continue;
        if (s_st.top[sx] == 255) s_st.top[sx] = (uint8_t)sy;
        s_st.bottom[sx] = (uint8_t)sy;
      }
    }
    for (int i = 0; i < 64; i++) s_st.root[i] = (uint8_t)lroundf(sqrtf(i) * 16);
  }
  const StickerPose pose  = sticker_pose(f.t);
  const float       turns = -spin_angle(f.t, sticker_own, true, 2, sticker_next_stop);
  s_st.sn = (int32_t)lroundf(sinf(turns * 2 * kPi) * 16384);  // the table would jerk
  s_st.cs = (int32_t)lroundf(cosf(turns * 2 * kPi) * 16384);
  glitter_begin(turns + cycle(f.t, 5200), f.t);
  if (black) memset(s_gt.foil, 0, sizeof(s_gt.foil));

  // Both eyes blink together, but wink one at a time.
  const int winks = (s_side < 0) != pose.other ? 0 : 1;
  for (int sx = 0; sx < FX_SIZE; sx++) {
    if (s_st.top[sx] == 255) continue;
    const float open = f.open / 256.0f * ((sx < HALF ? 0 : 1) == winks ? 1 - pose.shut : 1);
    const float top = s_st.top[sx] - 2, bottom = s_st.bottom[sx] + 1;
    s_st.lid[sx] = (int16_t)((bottom + (top - bottom) * open) * 16);
  }

  const float gx = -(f.gazeX - 512) * 4.5f / 512, gy = -(f.gazeY - 512) * 2.0f / 512;
  const float w  = LOGO_PUPIL_W * (0.75f + 0.55f * f.pupil / 1024);
  s_st.kx = (int32_t)(65536 / (w * w));
  s_st.ky = (int32_t)(65536 / (LOGO_PUPIL_H * LOGO_PUPIL_H));
  s_st.py = (int32_t)((LOGO_PUPIL_Y + gy) * 16);
  s_st.gy = (int32_t)((LOGO_GLINT_Y + gy * 0.3f) * 16);
  for (int i = 0; i < 2; i++) {
    s_st.px[i] = (int32_t)(((i ? LOGO_MIRROR - LOGO_PUPIL_X : LOGO_PUPIL_X) + gx) * 16);
    s_st.gx[i] = (int32_t)(((i ? LOGO_MIRROR - LOGO_GLINT_X : LOGO_GLINT_X) + gx * 0.3f) * 16);
  }

  s_st.star = 0;
  const float flare = event(f.t, 2600, 700, 57);
  if (flare >= 0) {
    // Somewhere on the glitter: try random places until one fits.
    for (uint32_t n = f.t / 2600 * 16, i = 0; i < 16; i++) {
      const uint32_t h = hash32(n + i);
      const int x = 25 + h % 190, y = 25 + (h >> 12) % 190, m = s_mem.sticker[y][x];
      if ((m != LOGO_GRIN * 32 && (m != LOGO_FOIL * 32 || black)) ||  // not on a line
          (x - 120) * (x - 120) + (y - 120) * (y - 120) > 95 * 95) continue;
      // It sticks to the turning logo, but its points stay upright.
      s_st.star_x = 120 + (((x - 120) * s_st.cs + (y - 120) * s_st.sn) >> 14);
      s_st.star_y = 120 + (((y - 120) * s_st.cs - (x - 120) * s_st.sn) >> 14);
      s_st.star   = (int32_t)(16 * sqrtf(26 * fsin(flare / 2)));
      break;
    }
  }
}

static inline uint16_t sticker_px(const Px& p) {
  // Position on the logo, 1/16 pixels from the top left.
  const int32_t  x  = FX_SIZE * 8 + ((p.x * s_st.cs + p.y * s_st.sn) >> 11);
  const int32_t  y  = FX_SIZE * 8 - ((p.y * s_st.cs - p.x * s_st.sn) >> 11);
  const int      sx = clampi(x >> 4, 0, FX_SIZE - 1), sy = clampi(y >> 4, 0, FX_SIZE - 1);
  const uint32_t t  = s_mem.sticker[sy][sx];
  uint16_t c;
  switch (t >> 5) {
    case LOGO_FUR: c = kLogoFur; break;
    case LOGO_EAR: c = kLogoEar; break;
    case LOGO_EYE: {
      const int32_t below = y - s_st.lid[sx];
      if (below < -20) {
        c = kLogoFur;
        break;
      }
      const int i = sx < HALF ? 0 : 1;
      const int32_t gx = x - s_st.gx[i], gy = y - s_st.gy;
      const int32_t g  = gx * gx + gy * gy;  // 1/256 square pixels
      static constexpr int32_t r1 = (int32_t)(LOGO_GLINT_R * LOGO_GLINT_R * 256);
      static constexpr int32_t r2 = (int32_t)(LOGO_RING_R * LOGO_RING_R * 256);
      if (g < r1) c = 0xFFFF;
      else if (g < r2) c = 0;
      else {
        const int32_t dx = x - s_st.px[i], dy = y - s_st.py;
        const int32_t d  = (dx * dx * s_st.kx + dy * dy * s_st.ky) >> 8;  // 65536 = edge
        c = dim(kLogoEye, clampi((d - 56000) >> 9, 0, 32));
      }
      if (below < 20) c = dim(c, clampi(below - 4, 0, 16) * 2);  // edge of the lid
      break;
    }
    default: {
      const int     row   = s_st.cell[sy];
      const uint8_t flake = s_gt.flake[row & 63][(s_st.cell[sx] + s_gt.shift[row & 63]) & 63];
      c = (t >> 5) == LOGO_GRIN ? s_gt.grin[flake] : s_gt.foil[flake];
    }
  }
  c = dim(c, 32 - (t & 31));
  if (s_st.star) {
    int32_t dx = p.sx - s_st.star_x, dy = p.sy - s_st.star_y;
    dx = dx < 0 ? -dx : dx;
    dy = dy < 0 ? -dy : dy;
    if (dx < 32 && dy < 32) {
      const int32_t in = s_st.star - s_st.root[dx] - s_st.root[dy];  // four long points
      if (in > 0) c = mix(c, 0xFFFF, in * 3 > 32 ? 32 : in * 3);
    }
  }
  return c;
}

// --- Lines -----------------------------------------------------------------

static uint8_t s_fx = FX_NONE;

bool fx_can_spin(uint8_t fx) {
  return fx == FX_VINYL || fx == FX_STICKER || fx == FX_STICKER_BLACK;
}

void fx_begin_frame(uint8_t fx, const FxFrame& f) {
  make_tables();
  s_side = g_eye_side == EYE_SIDE_LEFT ? -1 : 1;
  if (fx != s_fx) {
    s_fx        = fx;
    // s_mem belongs to someone else now.
    s_sy.loaded = s_sy.next = -1;
    s_vi.label_ready = s_st.ready = false;
    s_sp.mode = SPIN_OFF;
  }
  switch (fx) {
    case FX_GLITCH:  glitch_begin(f);  break;
    case FX_DISCO:   disco_begin(f);   break;
    case FX_LASER:   laser_begin(f);   break;
    case FX_TUNNEL:  tunnel_begin(f);  break;
    case FX_HYPNO:   hypno_begin(f);   break;
    case FX_GRIN:    grin_begin(f);    break;
    case FX_SYMBOLS: symbols_begin(f); break;
    case FX_KALEIDO: kaleido_begin(f); break;
    case FX_VINYL:   vinyl_begin(f);   break;
    case FX_ACID:    acid_begin(f);    break;
    case FX_STICKER: sticker_begin(f, false); break;
    case FX_STICKER_BLACK: sticker_begin(f, true); break;
  }
}

// Columns are the normal case (DISPLAY_ROTATE_CCW90).
template <uint16_t (*pixel)(const Px&)>
static void render_column(int sx, int from, int to, uint16_t* out) {
  Px p;
  p.sx = (uint16_t)sx;
  p.x  = 2 * sx - (FX_SIZE - 1);
  const Polar* const pol = s_polar[(p.x < 0 ? -p.x : p.x) >> 1];
  for (int sy = from; sy < to; sy++) {
    p.sy = (uint16_t)sy;
    p.y  = (FX_SIZE - 1) - 2 * sy;
    const Polar& q = pol[sy < HALF ? HALF - 1 - sy : sy - HALF];
    int32_t      a = p.x < 0 ? 2048 - q.a : q.a;
    if (p.y < 0) a = -a;
    p.r     = q.r;
    p.a     = a & 4095;
    out[sy] = pixel(p);
  }
}

template <uint16_t (*pixel)(const Px&)>
static void render_row(int sy, int from, int to, uint16_t* out) {
  Px p;
  p.sy = (uint16_t)sy;
  p.y  = (FX_SIZE - 1) - 2 * sy;
  for (int sx = from; sx < to; sx++) {
    p.sx = (uint16_t)sx;
    p.x  = 2 * sx - (FX_SIZE - 1);
    to_polar(p.x, p.y, &p.r, &p.a);
    out[sx] = pixel(p);
  }
}

typedef void (*LineFn)(int index, int from, int to, uint16_t* out);
struct Design {
  LineFn column, row;
};
#define FX_PIXEL(px) {render_column<px>, render_row<px>}
static const Design k_designs[] = {
    {nullptr, nullptr},  // FX_NONE; the order is that of FxId
    {glitch_column, render_row<glitch_px>},
    FX_PIXEL(disco_px),
    FX_PIXEL(laser_px),
    FX_PIXEL(tunnel_px),
    FX_PIXEL(hypno_px),
    FX_PIXEL(grin_px),
    FX_PIXEL(symbols_px),
    FX_PIXEL(kaleido_px),
    FX_PIXEL(vinyl_px),
    FX_PIXEL(acid_px),
    FX_PIXEL(sticker_px),
    FX_PIXEL(sticker_px),  // FX_STICKER_BLACK
};
static_assert(sizeof(k_designs) / sizeof(k_designs[0]) == FX_STICKER_BLACK + 1, "one entry per FxId");

void fx_render_line(bool column, uint16_t index, uint16_t* out) {
  // The part of the line that is inside the round glass. The table is symmetric.
  const Polar* const pol = s_polar[index < HALF ? HALF - 1 - index : index - HALF];
  int n = HALF;
  while (n > 0 && pol[n - 1].r >= 1024) n--;
  const int from = HALF - n, to = HALF + n;
  memset(out, 0, from * sizeof(*out));
  memset(out + to, 0, from * sizeof(*out));
  const Design& d = k_designs[s_fx];
  (column ? d.column : d.row)(index, from, to, out);
}
