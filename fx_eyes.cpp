// Computed eye designs, see fx_eyes.h.
//
// Each design has a begin function (once per frame, may use float) and a pixel
// function (about 45,000 times per frame: integers and table lookups only). Both cores run
// the pixel functions at the same time, so only the begin function may change anything.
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
#include "eye_gallery.h"
#include "eye_runtime.h"
#include "fx_eyes.h"
#include "fx_aurora.h"
#include "fx_music.h"
#include "render_cores.h"
#include "fx_show.h"
#include "fx_touch.h"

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

// For the neon designs.
struct Neon {
  uint8_t hue, tint, light;  // tint: 0 = saturated .. 7 = almost white; light: 0 .. 32
};

// For FX_KITTIES.
static constexpr int KIT_N     = 22;  // cats per ring, even; the colors repeat after as many rings
static constexpr int KIT_FACES = 5;
static constexpr int KIT_TILE  = 64;
static constexpr int KIT_SIZES = 16;
static constexpr int KIT_GRID  = 8;  // pixels
static constexpr int KIT_NODES = FX_SIZE / KIT_GRID + 1;
struct KitNode {
  uint16_t u, v;  // outward and around the pupil; 65536 = as far as once around
  uint16_t size;  // of a cat, 1/256 pixels
};
struct Kitty {
  uint8_t hue, body, face;  // body, face: light, 0 .. 32
  uint8_t look;             // KitFace
  int8_t  tilt;
};

static constexpr int HYPNO_DENT = 3600;  // steps of the squared distance to the finger

struct Color {
  float r, g, b;  // 0 .. 1
};

// For FX_VORTEX.
struct VoRing {
  int32_t  off;       // turned by so much, 4096 = one pair of tiles
  int16_t  gain;      // how sharp the edges between the sectors are
  int16_t  depth;     // -16 .. 16: kind of the ring, in between at its edges
  int16_t  smear;     // added to it: 16 = no rings any more, only arms
  uint16_t light, dark;
};
// For FX_SCOPE.
struct ScPoint {
  int16_t from, to;   // the line within this column, 1/4 of a unit
  int16_t thin;       // * 256: turns the distance in y into the one from the line
};
static constexpr int kVoRings = 512, kScTraces = 5, kScCols = 480;
static constexpr int kHoRows = 88, kHoCols = 512;

// Working memory of the active design.
static union {
  Aurora   aurora;
  Show     show;
  int8_t   sdf[2][HALF][FX_SIZE];  // the symbol on show and the next one
  uint16_t wedge[64][128];
  struct {
    int16_t field[HALF + 1][HALF + 1];
    Fluid   fluid;
    int16_t stir[HALF * HALF * 27 / 25 / 32 + 1][2];  // cos, sin by the squared distance
  } acid;
  int16_t  dent[HYPNO_DENT];
  struct {
    Color    sharp[512];  // 8 frames of the tunnel, 64 steps each
    uint16_t look[512];   // the same, blurred by the speed
    int16_t  jag[1024];   // how far each direction is ahead, 1024 per frame
  } warp;
  Spread::Node gaze[kGazeNodes];
  uint8_t  label[LOGO_SIZE][LOGO_SIZE];
  uint8_t  sticker[FX_SIZE][FX_SIZE];
  struct {
    uint8_t  heat[kHoRows][kHoCols];  // [distance from the hole][angle]
    int16_t  bend[256];               // rows per unit of distance, * 65536
    uint16_t color[256];              // by the heat
  } hole;
  uint16_t ping[256];                 // FX_PING_PONG: the flash or the rings, by the distance
  VoRing   vortex[kVoRings];
  struct {
    ScPoint line[kScTraces][kScCols];
    uint16_t glow[kScTraces][64];
    float   now[kScCols], echo[kScCols], y[kScCols];  // too large for the stack
  } scope;
  struct {
    uint8_t tile[KIT_FACES][KIT_TILE][KIT_TILE];  // pictures of the cats, material * 32 + step
    KitNode node[KIT_NODES][KIT_NODES];           // where on them the pixels of a grid lie
    Neon    neon[KIT_SIZES][256];                 // [size of the cat][texel]
    Kitty   cat[KIT_N][KIT_N];                    // [ring][place]
  } kit;
  struct {
    uint32_t beam[5][256];    // light at this distance from the beam, see light_pack()
    uint16_t left[512][3];    // light left behind per direction, 255 * 128 = full
    uint32_t smear[512];      // the same for the pixels
  } laser;
} s_mem;

// Tables that belong to one design or two. Only one design is on show, so they share their memory
// too: internal RAM is short, and without enough of it the WiFi stops answering. All of it is 0 when
// a design begins, so what is not filled in every frame needs a flag that says whether it is ready.
static constexpr int kDiscoRows = 20, kDiscoCols = 40, kMawStars = 3;
struct GlitchTables {
  uint16_t fiber[1024];
  uint16_t bright[1024];  // 52 .. 256
  bool     ready;
  int16_t  shift[FX_SIZE];
  uint8_t  split[FX_SIZE];
  uint8_t  light[FX_SIZE];
  uint8_t  mode[FX_SIZE];  // 1 = swapped channels, 2 = noise
  uint32_t noise;
};
struct DiscoTables {
  bool     ready;
  int8_t   row[FX_SIZE];       // -1 = joint
  int32_t  inv[FX_SIZE];       // 1 / width of the ball in this line, * 65536
  int16_t  asin_[513];         // 0 .. 1024 = quarter turn
  uint8_t  cols[kDiscoRows];
  uint16_t color[kDiscoRows][kDiscoCols];
  int32_t  rot;
};
struct TunnelTables {
  int16_t shape[1024];  // distance factor per direction, * 16384
  int32_t rot, twist, fly;
  uint8_t hue;
  bool    warp;  // the flight of a drop, s_mem.warp
  int32_t core;  // its light in the depth, 0 .. 32
  int32_t scale; // 512; less = longer frames
};
struct GrinTables {
  int16_t  up[FX_SIZE], lo[FX_SIZE], cutU[FX_SIZE], cutL[FX_SIZE], bow[FX_SIZE];
  uint8_t  side[FX_SIZE];  // light on the tooth: 0 = gap between teeth .. 32
  uint16_t lip, fur, mouth;
  int32_t  furLight, scroll;
};
struct KaleidoTables {
  uint8_t wedge[1024];
  bool    ready;
  int32_t rot;
};
struct GlitterTables {
  bool     ready;
  uint8_t  flake[64][64];
  uint8_t  shift[64];  // per row of flakes, so that they do not line up
  uint16_t foil[256], grin[256];
};
struct VinylTables {
  uint8_t  groove[1024];
  bool     ready;
  uint16_t sheen[1024];
  uint16_t rim;
  int32_t  sn, cs;
  bool     quiet;        // no scratching by itself
  bool     label_ready;  // s_mem.label: a copy of the logo, flash is slower
};
struct AcidTables {
  uint16_t palette[1024];
  bool     ready, stirred;  // stirred: the palette is that of a drop
};
struct TrippyTables {
  bool     ready;                 // s_mem.sticker: logo_neon, top row first
  float    away[32];              // step -> distance in pixels
  Neon     neon[256];
  int16_t  sn[256], cs[256];      // turn and size, by r / 4
  int16_t  bend_x[2][FX_SIZE], bend_y[2][FX_SIZE];  // 1/16 pixels, straight and diagonal
  uint8_t  hue_x[FX_SIZE], hue_y[FX_SIZE];
  uint8_t  top[FX_SIZE], bottom[FX_SIZE];           // as in s_st
  int16_t  lid[FX_SIZE];
  uint8_t  shape[5][256];         // pupil_shape() * 128, by angle
  uint16_t pupil[256];            // 65536 / radius, by angle
  int32_t  px[2], py;             // 1/16 pixels
  uint8_t  eye_hue;
};
struct MawTables {
  float    upper[FX_SIZE], lower[FX_SIZE];  // the curves, by column of the logo, pixels from the top
  // Per column of the display, 1/16 pixels: column of the logo, the opening, its center
  // line, and where its edges are on the logo.
  int16_t  u[FX_SIZE], up[FX_SIZE], lo[FX_SIZE], mid[FX_SIZE], from_up[FX_SIZE], from_lo[FX_SIZE];
  int32_t  shrink;                          // logo pixels per pixel, * 1024
  int32_t  lips;                            // depth of the shadow in the mouth, 0 = none
  int32_t  sn, cs;
  // Colored stars around the cat: small ones, one in each field of 32 x 32 pixels, and
  // big ones in fields of 64 x 64.
  struct Spark { uint8_t x, y, size; uint16_t color; } spark[2][8][8];
  uint8_t  drift[2][8];
  int32_t  star_x[kMawStars], star_y[kMawStars], star[kMawStars];
  int32_t  in;                              // place in the round
};
static union {
  GlitchTables  glitch;
  TunnelTables  tunnel;
  GrinTables    grin;
  KaleidoTables kaleido;
  AcidTables    acid;
  struct {
    DiscoTables ball;
    MawTables   maw;      // FX_DISCO_GRIN has both
  } disco;
  struct {
    GlitterTables glitter;  // the stickers and FX_CAT_TUNNEL
    VinylTables   vinyl;    // the record has both
  } foil;
  struct {
    bool         ready;     // color
    uint16_t     color[8][256];
    TrippyTables trippy;    // FX_KITTIES only has the colors
  } neon;
} s_own;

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

static Color mix(const Color& a, const Color& b, float part_b) {
  return {a.r + (b.r - a.r) * part_b, a.g + (b.g - a.g) * part_b, a.b + (b.b - a.b) * part_b};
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

// For FxFrame::song: 0, and 1 from the last way_ms before each multiple of every_ms on. So it arrives
// exactly there, on the 1 of a bar.
static float landing(uint32_t song, uint32_t every_ms, uint32_t way_ms) {
  return smooth(every_ms - way_ms, every_ms, song % every_ms);
}
// Turns, in steps: 1 / steps at every multiple of every_ms, begun way_ms before.
static float stepped(uint32_t song, uint32_t every_ms, uint32_t way_ms, uint32_t steps) {
  return (song / every_ms % steps + landing(song, every_ms, way_ms)) / steps;
}
// An event of a fixed length that begins `from` after each multiple of every_ms: 0 .. 1, otherwise -1.
static float planned(uint32_t song, uint32_t every_ms, uint32_t from, uint32_t length_ms) {
  const uint32_t in = song % every_ms;
  return in >= from && in < from + length_ms ? (float)(in - from) / length_ms : -1;
}

// Neon colors that are all equally bright: azure, violet, magenta, pink, orange and back again.
static Color neon(float turns) {
  static const Color kNeon[] = {{0, 0.6f, 1}, {0.65f, 0.42f, 1}, {1, 0.3f, 1}, {1, 0.36f, 0.5f}, {1, 0.42f, 0},
                                {1, 0.42f, 0}};
  const float at = 4 * (1 - fabsf(2 * (turns - floorf(turns)) - 1));
  const int   i  = (int)at;
  return mix(kNeon[i], kNeon[i + 1], at - i);
}

// The same with all hues, in a circle. The bright ones are a little dimmed, to fit the others.
static Color neon_wheel(float turns) {
  static const Color kWheel[] = {{0, 0.6f, 1},     {0.65f, 0.42f, 1}, {1, 0.3f, 1},      {1, 0.36f, 0.5f},
                                 {1, 0.42f, 0},    {0.7f, 0.76f, 0},  {0, 0.8f, 0.17f},  {0, 0.75f, 0.8f}};
  const float at = 8 * (turns - floorf(turns));
  const int   i  = (int)at;
  return mix(kWheel[i & 7], kWheel[(i + 1) & 7], at - i);
}

// A push at the drop: turns that get slower until they are over after sec seconds. At the end the
// picture has to look as if nothing had been turned.
static float drop_turn(const FxFrame& f, float turns, float sec) {
  if (f.drop_s >= sec) return 0;
  const float left = 1 - f.drop_s / sec;
  return turns * (1 - left * left * left);
}
// The turns for a small drop: fewer, but always whole units, or it would jump. unit: after so many
// turns the picture looks the same.
static float drop_part(const FxFrame& f, float turns, float unit = 1) {
  return f.force >= 1 ? turns : unit * max(1.0f, roundf(turns * f.force / unit));
}
// How long a small drop takes instead of sec seconds. For designs that cover themselves in neon while
// they race: with half the neon they would flicker, so they show all of it, but not for as long.
static float drop_time(const FxFrame& f, float sec) { return sec * (0.5f + 0.5f * f.force); }
// Swells and goes away again within sec seconds after the drop, 0 .. 1.
static float drop_swell(const FxFrame& f, float sec) {
  return f.drop_s >= sec ? 0 : f.force * smooth(0, 0.3f, f.drop_s / sec) * (1 - smooth(0.4f, 1, f.drop_s / sec));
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
  bool     first;     // it is the first one of this touch
  float    apart;     // this display started from another angle than the touched one
  float    lag;       // error at lag_t that is left over from before the message
  uint32_t lag_t;
  struct { uint32_t t; float angle; } past[8];  // for the speed
  uint8_t  past_n;
} s_sp;

static constexpr float    kMaxSpeed = 6;         // turns/s; faster looks like flicker
static constexpr uint32_t kCoastMs = 200;        // without news the picture moves on this long
static constexpr uint32_t kLostMs = 1000;        // following: the other board is gone
static constexpr float    kRecordDrive = 0.4f;   // turns/s; designs that turn faster by themselves are records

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
  s_sp.apart  = 0;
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
  if (!s_sp.remote || s_sp.mode != SPIN_HELD) s_sp.first = true;
  s_sp.mode   = other.held ? SPIN_HELD : SPIN_FREE;
  s_sp.remote = true;
  s_sp.t      = other.t;
  s_sp.angle  = other.angle;
  s_sp.speed  = other.speed;
  s_sp.news   = true;
}

// The clock was set, or the other board is gone.
static bool spin_lost(uint32_t t) {
  const int32_t age = (int32_t)(t - s_sp.t);
  return age < -1000 || age > 60000 || (s_sp.mode == SPIN_HELD && s_sp.remote && age > (int32_t)kLostMs);
}

// Another way to lose the momentum: rolls on, and then swings back and forth around the
// place where it ends, a few times and softer each time. All from the time since it was
// let go, so it looks the same at any frame rate. speed: turns per second.
struct Swing {
  float speed, roll, last;  // last: speed after the roll, where the swinging starts
  explicit Swing(float pushed) {
    speed = pushed / (1 + 0.25f * fabsf(pushed));  // hard pushes are too fast to look at
    roll  = 0.9f + 0.9f * fabsf(speed);
    last  = 0.9f * speed / (1 + 0.9f * fabsf(speed));
  }
  static constexpr float kPeriod = 1.6f, kLength = 10;  // seconds
  float way() const { return last * roll + (speed - last) * roll / 3; }
  float at(float sec) const {
    if (sec < roll) {
      const float left = 1 - sec / roll;
      return last * sec + (speed - last) * roll / 3 * (1 - left * left * left);
    }
    sec -= roll;
    const float a = 2 * kPi / kPeriod;
    return way() + last / a * sinf(a * sec) * expf(-0.42f * sec) * smooth(kLength, 0.7f * kLength, sec);
  }
};

// Angle at time t. own(t): the design's own movement on this display. mirrored: the
// displays turn against each other. settle: seconds per turn to find back to it. pause: if
// given, the own movement only goes on at the first pause(time) after the momentum is gone.
// swings: see Swing.
static float spin_target(uint32_t t, float (*own)(uint32_t), bool mirrored, float settle,
                         uint32_t (*pause)(uint32_t), bool swings) {
  float angle = own(t);
  if (s_sp.mode != SPIN_OFF) {
    const float sign = mirrored && s_sp.remote ? -1 : 1;
    if (spin_lost(t)) {
      s_sp.mode = SPIN_OFF;
    } else if (s_sp.mode == SPIN_HELD) {
      angle = sign * spin_held_angle(t) + s_sp.apart;
    } else {
      const float sec  = max((int32_t)(t - s_sp.t), (int32_t)0) / 1000.0f;
      const float held = sign * s_sp.angle + s_sp.apart;
      // Relative to the own movement, so that the record does not stop first.
      const float drive = pause ? 0 : wrap(own(s_sp.t + 10) - own(s_sp.t - 10)) * 50;
      const float speed = sign * s_sp.speed - drive;
      // The momentum fades with the 4th power: fast turns slow down soon, slow ones roll on.
      // Only a record that was held back is at its speed again at once.
      const bool  held_back = fabsf(drive) > kRecordDrive && speed * drive < 0;
      const int   power = held_back ? 3 : 5;  // of the angle
      float run = held_back ? 0.6f + 0.8f * fabsf(speed) : 3.5f + 0.9f * fabsf(speed);  // seconds until it is gone
      float way = speed * run / power;        // turns until then
      const float dir = speed < 0 ? -1 : 1;
      // Rather rolls on to where it has to go than back, unless it has its own speed.
      const auto onwards = [&](float turns) {
        return fabsf(speed) > 0.12f && fabsf(drive) < kRecordDrive && turns * dir < -0.12f ? turns + dir : turns;
      };

      const Swing swing(speed);
      if (swings) {
        run = swing.roll + Swing::kLength;
        way = swing.way();
      }
      uint32_t from  = s_sp.t;  // the own movement goes on
      float    start = 0, rest = 0;
      if (!pause) {
        start = wrap(held - own(from));
        rest  = -wrap(start + way);
        if (!swings) rest = onwards(rest);
      } else if (fabsf(speed) < 0.6f) {
        from  = pause(s_sp.t + (uint32_t)((run + 0.5f + settle) * 1000));
        start = wrap(held - own(from));
        rest  = onwards(-wrap(start + way));
      } else {
        // Roll a little shorter or longer, so that it ends exactly at a pause.
        const float shortest = 0.6f * way * dir;
        for (int i = 0; i < 6; i++) {
          from  = pause(from + 1);
          start = wrap(held - own(from));
          way   = -start * dir;
          while (way < shortest) way += 1;
          run = power * way / fabsf(speed);
          way *= dir;
          if (run * 1000 < from - s_sp.t + 300) break;
        }
      }
      if ((int32_t)(t - from) < 0) angle = own(from);
      const float end  = rest == 0 ? run : run + 0.5f + settle * fabsf(rest);
      const float left = 1 - min(1.0f, sec / run);
      if (sec >= end && (int32_t)(t - from) >= 0) s_sp.mode = SPIN_OFF;
      else angle += start +
                    (swings ? swing.at(sec) : way * (1 - left * left * left * (held_back ? 1 : left * left))) +
                    rest * smooth(0, end, sec);
    }
  }
  return angle;
}

// Angle to show in the frame at time t, for a function like spin_target(). circle: whole
// turns look the same.
template <class Target>
static float spin_show(uint32_t t, bool circle, Target target) {
  if (s_sp.news) {
    s_sp.news = false;
    s_sp.lag   = s_sp.shown - target(s_sp.shown_t);
    if (circle) s_sp.lag = wrap(s_sp.lag);
    s_sp.lag_t = s_sp.shown_t;
  }
  float angle = target(t);
  if (s_sp.mode != SPIN_OFF && s_sp.remote) {
    // Glide over the small errors between two messages.
    angle += s_sp.lag * expf(-(float)max((int32_t)(t - s_sp.lag_t), (int32_t)0) / 60);
  }
  s_sp.shown_t = t;
  s_sp.shown = angle;
  return angle;
}

static float spin_angle(uint32_t t, float (*own)(uint32_t), bool mirrored, float settle,
                        uint32_t (*pause)(uint32_t) = nullptr, bool swings = false) {
  const auto target = [=](uint32_t at) { return spin_target(at, own, mirrored, settle, pause, swings); };
  if (s_sp.news && s_sp.first) {
    s_sp.first = false;
    s_sp.apart = 0;
    if (mirrored) {
      // The cats do not always mirror each other. They keep their distance then, because
      // jumping to the mirrored angle looks wrong.
      const float apart = wrap(s_sp.shown - target(s_sp.shown_t));
      if (fabsf(apart) > 0.1f) s_sp.apart = apart;  // less is only the delay of the radio
    }
  }
  return spin_show(t, true, target);
}

// The same touch for designs that wobble instead of spinning, like jelly; the displays
// mirror each other. The angle is how far the finger pulls it away from rest. The further,
// the less it follows. Let go, it swings back and forth until it rests.
static constexpr float kSwing = 2 * kPi / 1.5f;  // one swing takes 1.5 s

static float soft_limit(float x) { return x / sqrtf(1 + x * x); }  // to -1 .. 1

struct Wobble {
  float swing;   // -1 .. 1, > 0 = clockwise
  float energy;  // 0 .. 1, how strongly it is stirred; only rises and fades
};
// Exact values at time t, while s_sp.mode is not SPIN_OFF.
static Wobble wobble_at(uint32_t t) {
  const float sign = s_sp.remote ? -1 : 1, push = soft_limit(s_sp.speed / kSwing);
  if (s_sp.mode == SPIN_HELD) {
    const float swing = soft_limit(spin_held_angle(t));
    return {sign * swing, min(1.0f, sqrtf(swing * swing + push * push))};
  }
  const float start = soft_limit(s_sp.angle), rest = 1 - start * start;
  const float speed = push * rest * sqrtf(rest);  // the same speed as in the hand
  const float size  = sqrtf(start * start + speed * speed);
  const float fade  = 1.2f + 3.3f * size;  // seconds
  const float sec   = max((int32_t)(t - s_sp.t), (int32_t)0) / 1000.0f;
  if (sec >= fade) {
    s_sp.mode = SPIN_OFF;
    return {0, 0};
  }
  const float left = (1 - sec / fade) * (1 - sec / fade), a = sec * kSwing;
  return {sign * left * (start * cosf(a) + (speed + 2 * start / fade / kSwing) * sinf(a)), left * size};
}

static Wobble wobble(uint32_t t) {
  static float    energy = 0;
  static uint32_t energy_t = 0;
  // Radio and grabbing need it as the way of the finger, like the other designs.
  const float way = spin_show(t, false, [](uint32_t at) -> float {
    if (s_sp.mode != SPIN_OFF && spin_lost(at)) s_sp.mode = SPIN_OFF;
    if (s_sp.mode == SPIN_OFF) return 0;
    const float swing = min(0.98f, max(-0.98f, wobble_at(at).swing));
    return swing / sqrtf(1 - swing * swing);
  });
  const float goal = s_sp.mode == SPIN_OFF ? 0 : wobble_at(t).energy;
  // The speed of a finger is uneven, so the energy follows a little later.
  const int32_t ms = (int32_t)(t - energy_t);
  energy   = ms < 0 || ms > 1000 ? 0 : goal + (energy - goal) * expf(-ms / 120.0f);
  energy_t = t;
  return {soft_limit(way), energy};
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
static bool s_first;  // first frame since another design was on show
static Hand s_hand;  // the fingers, for designs in fx_tracks_fingers()

// How all cat eyes react to s_hand. They look at the finger, the other eye squints at it
// across the nose. The pupils become slits while it stays and open wide afterwards. Poked
// or tapped, they blink.
static FxGaze gaze_at_hand(void) {
  static float blink = 1;  // seconds since it was poked
  const Hand&  h = s_hand;
  if (!h.active || h.fresh) blink = 1;
  if (!h.active) return {false, 0, 0, 0, 0, 256};
  if (blink < 1) blink += h.dt;
  const bool poked = h.came && h.x * h.x + h.y * h.y < 0.16f;
  const bool tapped = h.left && h.tapped();
  if ((poked || tapped) && blink > 0.45f) blink = 0;

  const int side = g_eye_side == EYE_SIDE_LEFT ? -1 : 1;
  FxGaze    g{true};
  g.weight = smooth(0, 1, h.pull);
  // The finger is next to the other eye: far over there, the more so the further out it is.
  g.x = (h.remote ? -0.45f - 0.15f * h.x : h.x) * side;
  g.y = h.y * (h.remote ? 0.6f : 0.8f);  // up and down the lids are in the way
  const float far = sqrtf(g.x * g.x + g.y * g.y);
  if (far > 0.66f) {
    g.x *= 0.66f / far;
    g.y *= 0.66f / far;
  }
  g.pupil = -smooth(0, 1, h.pull) * (0.45f + 0.55f * h.charge) + 0.8f * h.burst;
  const float shut  = smooth(0, 0.07f, blink) * smooth(0.30f, 0.12f, blink);
  g.open = (int)(256 * (1 - shut));
  return g;
}

// --- Glitch cat ------------------------------------------------------------
// A neon cat eye on a bad video connection. Mostly calm; in bursts, bands of it
// jump sideways and the color channels drift apart: on the 1 of every second bar, and as a
// longer one through the last two beats of a phrase. It has the shape of the almond
// eyes: it uses their tables, the iris follows the pointed pupil and the lids
// continue the outline painted on the head.

static GlitchTables& s_gs = s_own.glitch;

static constexpr uint16_t kScanColor = 0xCFFF;  // bright line while blinking

static void glitch_tables(void) {
  if (s_gs.ready) return;
  s_gs.ready = true;
  for (int i = 0; i < 1024; i++) {
    s_gs.fiber[i] = (uint16_t)((i * 40 + (s_sin[(i * 13) & 1023] * 489 >> 14) +
                                (s_sin[(i * 29 + 200) & 1023] * 230 >> 14)) & 1023);
    s_gs.bright[i] = (uint16_t)(154 + (s_sin[i] * 102 >> 14));
  }
}

// How far the bands of a burst are displaced, in units of the design.
struct GlitchSize {
  uint8_t split, split_range, split_more, shift;
};

// blast: 0 .. 1, a drop tears the whole picture to pieces. real: a clock that does not speed up.
static void glitch_bands(uint32_t t, uint32_t song, const GlitchSize& size, float blast, uint32_t real) {
  s_gs.noise = t / 40;
  const float burst = max(planned(song, 4000, 0, 500), planned(song, 16000, 15000, 1000));
  const uint32_t step = blast > 0 ? real / 155 : song / 125;  // four per beat
  int      sy     = 0;
  uint32_t band   = 0;
  while (sy < FX_SIZE) {
    const uint32_t h1   = hash32(step * 131 + band++);
    const int      rows = burst >= 0 || blast > 0 ? 6 + (int)(h1 % 34) : FX_SIZE;
    int            shift = 0, split = 3, mode = 0;
    if (blast > 0) {
      const int side = band & 1 ? 1 : -1;  // neighbors are torn apart
      split += (int)(blast * (10 + (h1 >> 8) % 26));
      shift  = (int)(side * blast * (20 + (h1 >> 16) % 130));
      mode   = blast < 0.3f ? 0 : (h1 >> 24) % 5 == 0 ? 1 : (h1 >> 24) % 11 == 1 ? 2 : 0;
    } else if (burst >= 0) {
      split = size.split + (int)((h1 >> 8) % size.split_range);
      if (((h1 >> 12) & 3) == 0) {
        shift = (int)((h1 >> 16) % (2 * size.shift)) - size.shift;
        split += size.split_more;
        if (((h1 >> 24) & 3) == 0) mode = 1;
        else if (((h1 >> 24) & 7) == 1) mode = 2;
      }
    }
    for (int i = 0; i < rows && sy < FX_SIZE; i++, sy++) {
      s_gs.shift[sy] = (int16_t)shift;
      s_gs.split[sy] = (uint8_t)split;
      s_gs.mode[sy]  = (uint8_t)mode;
      // Scan lines, and a soft bright bar that slowly rolls down.
      const float bar = fabsf(cycle(t, 4000) * 1.4f - 0.2f - sy / (float)FX_SIZE);
      const float light = (sy % 4 < 2 ? 200 : 140) + 55 * (1 - smooth(0, 0.09f, bar));
      s_gs.light[sy]  = (uint8_t)(light + (255 - light) * blast);
    }
  }
}

static inline uint16_t glitch_noise(int sx, int sy) {
  const int32_t n = hash32((uint32_t)(sx / 4 * 977 + sy / 2) + s_gs.noise * 7919) & 255;
  return rgb(n >> 1, n >> 2, n >> 1);
}

// The row after the last one of the band that begins at sy. Rows of one band share
// shift, split and mode.
static inline int band_end(int sy, int to) {
  int end = sy + 1;
  while (end < to && s_gs.shift[end] == s_gs.shift[sy] && s_gs.split[end] == s_gs.split[sy] &&
         s_gs.mode[end] == s_gs.mode[sy]) {
    end++;
  }
  return end;
}

static inline uint16_t glitch_rgb(int32_t r, int32_t g, int32_t b, int sy) {
  const int32_t l = s_gs.light[sy];
  return s_gs.mode[sy] == 1 ? rgb(g * l >> 8, (b >> 1) * l >> 8, r * l >> 8)
                            : rgb(r * l >> 8, g * l >> 8, b * l >> 8);
}

// The same for the rows from .. to - 1 of one column, all in one band.
static void glitch_mix(const uint8_t (*c)[FX_SIZE], int from, int to, uint16_t* out) {
  const int            mode = s_gs.mode[from];
  const uint8_t* const r = c[mode ? 1 : 0];
  const uint8_t* const g = c[mode ? 2 : 1];
  const uint8_t* const b = c[mode ? 0 : 2];
  for (int sy = from; sy < to; sy++) {
    const uint32_t l = s_gs.light[sy];  // * 256, the packing drops the rest
    out[sy] = (uint16_t)((r[sy] * l & 0xF800) | ((g[sy] >> mode) * l >> 5 & 0x07E0) |
                         (b[sy] * l >> 11));
  }
}

template <uint16_t (*pixel)(const Px&)>
static void render_column(int sx, int from, int to, uint16_t* out);

static struct {
  uint8_t  col[3][128];   // from the center of the pupil to the rim, for this frame
  bool     ready;
  int32_t  cx, cy;
  // Lid edges per column in 1/16 pixels from the top, and the depth of their shadow.
  int16_t  top[FX_SIZE], bottom[FX_SIZE];
  int32_t  shade;
  float    drop;  // gap between the painted outline and the upper lid, pixels
  bool     blink;
  const EyeRuntime* eye;
  int      size;  // width and height of the iris in pixels
  // [column][row], in PSRAM: depth * 512 + brightness. nullptr = no memory.
  uint16_t* iris;
  int16_t  iy[FX_SIZE];  // per row: the row of the iris
  bool     touched;      // the iris is arranged around the finger, s_mem.gaze
} s_ga;

static constexpr int kScanEdge = 40;  // half height of the bright line, 1/16 pixels
// Of the gap between the painted outline and the upper lid that the almond eyes have:
// this one is open a little further.
static constexpr float kGlitchDrop = 0.5f;

static inline uint16_t almond_texel(int col, int row) {
  // The table has 127 for the thinnest pupil and 0 for the rim.
  const uint32_t p = pgm_read_word(s_ga.eye->polar + row * s_ga.size + col);
  const int32_t  q = 127 - (p & 127), a = p >> 7;
  return (uint16_t)(q << 9 | s_gs.bright[(s_gs.fiber[a << 1] + q * 8) & 1023]);
}
static inline int32_t almond_color(uint32_t texel, int ch) {
  return s_ga.col[ch][texel >> 9] * (texel & 511) >> 8;
}

// Column or row of the iris for a coordinate relative to its center.
static inline int almond_index(int32_t v) { return clampi((v + s_ga.size) >> 1, 0, s_ga.size - 1); }

static void almond_lids(const FxFrame& f) {
  const EyeRuntime& e = *f.eye;
  // As for the almond eyes: the upper lid sinks when the eye looks down.
  const float target = e.lid_drop_max - (e.lid_drop_max - e.lid_drop_min) * f.gazeY / 1023.0f;
  s_ga.drop          = (s_ga.drop * 3 + target) / 4;
  s_ga.shade         = max((int32_t)1, e.lid_shade * 16 * f.open / 256);
  s_ga.blink         = f.open < 250;
  const int16_t* const top    = e.lid_curves + (s_side < 0 ? 0 : 2 * FX_SIZE);
  const int16_t* const bottom = top + FX_SIZE;
  const int32_t        drop   = (int32_t)(s_ga.drop * kGlitchDrop * 16);
  auto edge = [](const int16_t* curve, int i) { return (int32_t)(int16_t)pgm_read_word(curve + i); };
  // Blinks like an old TV being switched off: the picture collapses to a straight line.
  const int32_t line = (edge(top, HALF) + drop + edge(bottom, HALF)) / 2;
  for (int i = 0; i < FX_SIZE; i++) {
    s_ga.top[i]    = (int16_t)(line + (edge(top, i) + drop - line) * f.open / 256);
    s_ga.bottom[i] = (int16_t)(line + (edge(bottom, i) - line) * f.open / 256);
  }
}

static void almond_begin(const FxFrame& frame) {
  FxFrame f = frame;
  if (!s_ga.ready) {
    s_ga.ready = true;
    glitch_tables();
    s_ga.eye   = f.eye;
    s_ga.size  = f.eye->iris_width;
    s_ga.drop  = (f.eye->lid_drop_min + f.eye->lid_drop_max) / 2.0f;
    const int n = s_ga.size;
    s_ga.iris   = (uint16_t*)ps_malloc(n * n * sizeof(uint16_t));
    for (int i = 0; s_ga.iris && i < n * n; i++) s_ga.iris[i] = almond_texel(i / n, i % n);
  }
  s_ga.cx    = -(f.gazeX - 512) * 32 / 512 - 9 * s_side;
  s_ga.cy    = (f.gazeY - 512) * 32 / 512;
  // Touched, it behaves like the baked cat eyes, see frame() in eye_functions.cpp. The bad
  // connection stays.
  const FxGaze gaze = gaze_at_hand();
  s_ga.touched = gaze.active;
  if (gaze.active) {
    Spread::make(s_mem.gaze, FX_SIZE, (FX_SIZE - 1 + s_ga.cx) / 2.0f, (FX_SIZE - 1 - s_ga.cy) / 2.0f,
                 gaze.x, gaze.y, s_ga.size * 0.47f, 0, gaze.weight);
    f.gazeY += (int16_t)((512 * (1 - gaze.y) - f.gazeY) * gaze.weight);
    f.pupil += (int32_t)(((gaze.pupil < 0 ? -118 : 1577) - f.pupil) * min(1.0f, fabsf(gaze.pupil)));
    f.open   = min(f.open, (int32_t)max(1, gaze.open));
  }
  almond_lids(f);

  for (int sy = 0; sy < FX_SIZE; sy++) {
    s_ga.iy[sy] = (int16_t)almond_index(2 * sy - (FX_SIZE - 1) + s_ga.cy);
  }
  // The depth of its edge makes the pupil; the colors start there.
  // At a drop it snaps shut and bursts open, and neon colors shoot out of it.
  const float age   = f.drop_s;
  const float blast = age < 2.6f ? f.force * smooth(0, 0.06f, age) * (1 - smooth(1.1f, 2.6f, age)) : 0;
  const float open  = blast * smooth(0.08f, 0.22f, age), snap = blast * (1 - smooth(0.08f, 0.22f, age));
  const float pupil = (0.08f + 0.22f * f.pupil / 1024) * (1 - 0.9f * snap) + 0.12f * open;
  for (int i = 0; i < 128; i++) {
    const float t = (i / 127.0f - pupil) / (1 - pupil);
    const float m = smooth(0.12f, 0.62f, t), l = smooth(0, 0.045f, t);
    s_ga.col[0][i] = (uint8_t)((255 * (1 - m) + 15 * m) * l);
    s_ga.col[1][i] = (uint8_t)((13 * (1 - m) + 255 * m) * l);
    s_ga.col[2][i] = (uint8_t)((160 * (1 - m) + 195 * m) * l);
    if (blast > 0) {
      const Color c = mix(neon_wheel(0.45f * i / 127 - 1.2f * age), {1, 1, 1}, 0.15f);
      s_ga.col[0][i] = (uint8_t)(s_ga.col[0][i] + (255 * c.r * l - s_ga.col[0][i]) * blast);
      s_ga.col[1][i] = (uint8_t)(s_ga.col[1][i] + (255 * c.g * l - s_ga.col[1][i]) * blast);
      s_ga.col[2][i] = (uint8_t)(s_ga.col[2][i] + (255 * c.b * l - s_ga.col[2][i]) * blast);
    }
  }

  glitch_bands(f.t, f.song, {7, 16, 9, 86}, blast, f.real);
}

// The lids jump along with the bands of the picture.
static inline int lid_column(int sx, int sy) {
  return clampi(sx + (s_gs.shift[sy] >> 1), 0, FX_SIZE - 1);
}

// Puts the lids over a finished pixel.
static inline uint16_t almond_lid(uint16_t px, int column, int sy) {
  const int32_t y  = sy * 16 + 8;
  const int32_t du = y - s_ga.top[column], dl = s_ga.bottom[column] - y;
  if (s_ga.blink && (abs(du) < kScanEdge || abs(dl) < kScanEdge)) return kScanColor;
  if (du <= 0 || dl <= 0) return 0;
  const int32_t d = min(du, dl * 4);
  return d < s_ga.shade ? dim(px, d * 32 / s_ga.shade) : px;
}

static inline int32_t almond_channel(int32_t x, int sy, int ch) {
  return almond_color(almond_texel(almond_index(x), s_ga.iy[sy]), ch);
}

// The place on the touched iris for a pixel that is displaced by x, in the units of Px.
static inline uint32_t almond_place(int u, int x) {
  return (uint32_t)clampi(u + (x >> 1) + s_ga.size / 2, 0, s_ga.size - 1);
}

// One pixel at a time, for rows. almond_column() draws the same picture faster.
static inline uint16_t almond_px(const Px& p) {
  const int lid = lid_column(p.sx, p.sy);
  if (s_gs.mode[p.sy] == 2) return almond_lid(glitch_noise(p.sx, p.sy), lid, p.sy);
  const int32_t x = p.x - s_ga.cx + s_gs.shift[p.sy];
  const int32_t k = s_gs.split[p.sy];
  if (s_ga.touched) {
    int u, v;
    Spread::Line(s_mem.gaze, FX_SIZE, true, p.sx).at(p.sy, u, v);
    const int row = almond_place(v, 0), shift = s_gs.shift[p.sy];
    const auto channel = [&](int by, int ch) { return almond_color(almond_texel(almond_place(u, by), row), ch); };
    return almond_lid(glitch_rgb(channel(shift + k, 0), channel(shift, 1), channel(shift - k, 2), p.sy), lid, p.sy);
  }
  const uint16_t c = glitch_rgb(almond_channel(x + k, p.sy, 0), almond_channel(x, p.sy, 1),
                                almond_channel(x - k, p.sy, 2), p.sy);
  return almond_lid(c, lid, p.sy);
}

// almond_channel() for the rows from .. to - 1 of one column, where x is constant.
static void almond_run(int32_t x, int from, int to, int ch, uint8_t* out) {
  const uint16_t* const iris = s_ga.iris + almond_index(x) * s_ga.size;
  for (int sy = from; sy < to; sy++) out[sy] = (uint8_t)almond_color(iris[s_ga.iy[sy]], ch);
}

// All three channels of the touched iris, for rows of one band.
static __attribute__((noinline)) void almond_touched(int sx, int from, int to, uint8_t (*out)[FX_SIZE]) {
  Spread::Line line(s_mem.gaze, FX_SIZE, true, sx);
  const int shift = s_gs.shift[from], k = s_gs.split[from], n = s_ga.size;
  for (int sy = from; sy < to; sy++) {
    int u, v;
    line.at(sy, u, v);
    const uint16_t* const iris = s_ga.iris + almond_place(v, 0);
    out[0][sy] = (uint8_t)almond_color(iris[almond_place(u, shift + k) * n], 0);
    out[1][sy] = (uint8_t)almond_color(iris[almond_place(u, shift) * n], 1);
    out[2][sy] = (uint8_t)almond_color(iris[almond_place(u, shift - k) * n], 2);
  }
}

static void almond_column(int sx, int from, int to, uint16_t* out) {
  if (!s_ga.iris) {
    render_column<almond_px>(sx, from, to, out);
    return;
  }
  uint8_t rgb_[3][FX_SIZE];
  const int32_t x0 = 2 * sx - (FX_SIZE - 1) - s_ga.cx;
  for (int sy = from; sy < to;) {
    const int begin = sy, end = band_end(sy, to);
    // Only the rows between the lids need a picture.
    const int lid  = lid_column(sx, sy);
    const int open = clampi((s_ga.top[lid] + 8) >> 4, begin, end);
    const int shut = clampi((s_ga.bottom[lid] + 7) >> 4, open, end);
    for (; sy < open; sy++) out[sy] = 0;
    if (s_gs.mode[begin] == 2) {
      for (; sy < shut; sy++) out[sy] = glitch_noise(sx, sy);
    } else if (sy < shut) {
      const int32_t x = x0 + s_gs.shift[sy], k = s_gs.split[sy];
      if (s_ga.touched) {
        almond_touched(sx, sy, shut, rgb_);
      } else {
        almond_run(x + k, sy, shut, 0, rgb_[0]);
        almond_run(x, sy, shut, 1, rgb_[1]);
        almond_run(x - k, sy, shut, 2, rgb_[2]);
      }
      glitch_mix(rgb_, sy, shut, out);
      sy = shut;
    }
    for (; sy < end; sy++) out[sy] = 0;
    // The lids change only the rows near their edges.
    const int near  = max((int)(s_ga.shade >> 4), kScanEdge >> 4) + 1;
    const int upper = min(open + near, end);
    for (int i = max(open - near, begin); i < upper; i++) out[i] = almond_lid(out[i], lid, i);
    for (int i = max(shut - near, upper); i < min(shut + near, end); i++) out[i] = almond_lid(out[i], lid, i);
  }
}

// --- Disco ball ------------------------------------------------------------
// Each mirror tile reflects one point of an imaginary club with moving spots. They sweep in step
// with the phrase, and on the 1 of every bar the colored ones change their color.

static DiscoTables& s_di = s_own.disco.ball;

// rot: 4096 = one turn. fill: extra white light on every tile, 0 = as dark as the club. calm: the
// club gets darker, and single tiles twinkle. flood: the same light on all tiles.
// hand: the finger is a white spotlight, and tapping sends a ring of colors around the ball.
// party: how much of the ball is white with neon dots instead.
static void disco_light(uint32_t t, uint32_t song, int32_t rot, float fill, float calm = 0, float flood = 0,
                        const Hand* hand = nullptr, float party = 0) {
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
  s_di.rot = rot;

  static constexpr int kSpots = 9;
  Color spot[kSpots + 1];
  float dir[kSpots + 1][3];
  int   spots = kSpots;
  for (int i = 0; i < kSpots; i++) {
    const float az = fsin(cycle(song, i & 1 ? 16000 : 8000) + i * 0.37f) * 0.36f;
    const float el = fsin(cycle(song, i & 2 ? 8000 : 16000) + i * 0.61f) * 0.23f;
    dir[i][0]      = fsin(az) * fcos(el);
    dir[i][1]      = fsin(el);
    dir[i][2]      = fcos(az) * fcos(el);
    spot[i]        = i % 4 == 0 ? Color{1.6f, 1.6f, 1.6f}
                            : hsv(i * 0.381f + stepped(song, 2000, 150, 8) * 3, 0.85f, 1.8f);
  }
  float fx = 0, fy = 0, fz = 1, ring = -1, glow = 0;
  if (hand) {
    // The tile under the finger, and the direction from where light gets reflected to us.
    fx = 0.93f * hand->x * s_side;
    fy = -0.93f * hand->y;
    fz = sqrtf(max(0.0f, 1 - fx * fx - fy * fy));
    dir[spots][0] = 2 * fz * fx;
    dir[spots][1] = 2 * fz * fy;
    dir[spots][2] = 2 * fz * fz - 1;
    const float light = 2.2f * smooth(0, 1, hand->pull) * (1 + hand->charge);
    spot[spots++] = {light, light, light};
    ring = hand->ring * 1.7f;  // how far it has come, as a straight line through the ball
    glow = 1.5f * hand->ringPower * smooth(2.0f, 1.2f, ring);
  }
  const Color room = hsv(cycle(t, 23000), 0.7f, 1);
  const float dark = 1 - 0.6f * calm;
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
      const float amb = (0.09f + 0.24f * clamp01(ry * 0.7f + 0.4f) + 0.22f * (h >> 24) / 255.0f) * dark;
      float own = fill * (0.5f + 0.5f * ((h >> 16) & 255) / 255.0f) + flood;
      if (calm > 0) {
        const float glint = fsin(cycle(t, 1900 + (h >> 20)) + (h & 1023) / 1024.0f);
        own += calm * 1.2f * smooth(0.86f, 1, glint);
      }
      Color c = {own + amb * (0.45f + 0.55f * room.r), own + amb * (0.45f + 0.55f * room.g),
                 own + amb * (0.45f + 0.55f * room.b)};
      if (glow > 0) {
        const float far = sqrtf(max(0.0f, 2 - 2 * (nx * fx + ny * fy + nz * fz)));
        const float off = (far - ring) / 0.17f;
        if (off * off < 1) {
          const Color wave = hsv(far * 0.8f + cycle(t, 5000), 0.9f, glow * (1 - off * off));
          c.r += wave.r;
          c.g += wave.g;
          c.b += wave.b;
        }
      }
      for (int s = 0; s < spots; s++) {
        float v = rx * dir[s][0] + ry * dir[s][1] + rz * dir[s][2];
        if (v < 0.86f) continue;
        v = (v - 0.86f) * 7.1f;
        v = v * v * v * dark;
        c.r += spot[s].r * v;
        c.g += spot[s].g * v;
        c.b += spot[s].b * v;
      }
      if (party > 0) {
        // One of three tiles, evenly spread. White and neon are about equally bright: whirling
        // around, the ball would flicker otherwise.
        const bool dot = hash32(i * 64 + j / 3) % 3 == (uint32_t)j % 3;
        c = mix(c, dot ? mix(neon_wheel((h >> 13 & 255) / 256.0f), {1, 1, 1}, 0.15f) : Color{0.73f, 0.73f, 0.73f}, party);
      }
      s_di.color[i][j] = rgb(c);
    }
  }
}

// Without a kick the ball stands still. At the drop all light goes on once and it
// gets a hard push, white with neon dots.
// The finger rolls the ball like a globe. It keeps the momentum, then turns on to where it
// would be by itself.
static void disco_begin(const FxFrame& f) {
  static float roll, speed;  // turns, in the scene
  if (s_hand.fresh || (!s_hand.active && fabsf(roll) < 0.002f)) roll = speed = 0;
  else if (s_hand.down) {
    // A point of the ball stays under the finger; at the edge it would race.
    const float deep = max(0.45f, sqrtf(max(0.0f, 1 - s_hand.x * s_hand.x - s_hand.y * s_hand.y)));
    roll += (s_hand.x - s_hand.fromX) / deep / (2 * kPi);
    speed = s_hand.vx / deep / (2 * kPi) * 1.5f;
  } else {
    roll += speed * s_hand.dt;
    speed *= expf(-s_hand.dt / 1.4f);
    if (fabsf(speed) < 0.25f) {
      const float back = 0.12f * s_hand.dt;
      roll = wrap(roll);
      roll = fabsf(roll) < back ? 0 : roll - copysignf(back, roll);
    }
  }
  const int32_t push  = (int32_t)(4096 * drop_turn(f, drop_part(f, 4), drop_time(f, 6)));
  const float   white = drop_time(f, 5);  // seconds
  const float   party = f.drop_s < white ? smooth(0.05f, 0.3f, f.drop_s) * (1 - smooth(white / 2, white, f.drop_s)) : 0;
  disco_light(f.real, f.song, (turn(f.t, 16000) + push) * -s_side - (int32_t)(roll * 4096) * s_side, 0, f.calm,
              1.3f * f.hit, s_hand.active ? &s_hand : nullptr, party);
}

// x as in Px, sy: line of the ball.
static inline uint16_t disco_tile(int32_t x, int sy) {
  const int row = s_di.row[sy];
  if (row < 0) return 0x0841;
  const int32_t s   = (x < 0 ? -x : x) * s_di.inv[sy] >> 16;
  int32_t       lon = s_di.asin_[s > 512 ? 512 : s];
  if (x < 0) lon = -lon;
  const int32_t c  = ((lon + s_di.rot) & 4095) * s_di.cols[row];
  const int32_t in = c & 4095;
  if (in < 260 || in > 3836) return 0x0841;
  return s_di.color[row][c >> 12];
}
static inline uint16_t disco_px(const Px& p) { return disco_tile(p.x, p.sy); }

// --- Laser -----------------------------------------------------------------
// A fan of beams that opens on the 1 of every bar and closes until the next one, to alternating
// sides, and turns. Where all meet it gets white. With the bars the colors move on. The beams
// leave light behind that fades, so whatever moves gets smeared. Can be turned by touch.

static constexpr int   kBeams      = 5;
static constexpr int   kLaserLight = 235;
static constexpr int   kTrail      = 512;    // directions per half turn; beams go through the middle
static constexpr float kTrailMs    = 320;    // the light left behind fades to 1/e in this time
static constexpr float kTrailGlow  = 0.55f;  // its brightness right behind the beam
static struct {
  uint8_t  glow[256];
  bool     ready;
  int32_t  sn[kBeams], cs[kBeams];
  float    at[kBeams];  // turns, in the latest frame
  uint32_t t;           // of the latest frame
  bool     running;     // s_mem.laser is that of the latest frame
} s_la;
static_assert(sizeof(s_mem.laser.beam) == kBeams * 256 * 4 && sizeof(s_mem.laser.smear) == kTrail * 4, "sizes");

// Three colors in one word, so that they can be added at once: 11 bits for red and green,
// 10 for half of blue. Enough for all beams and the light behind them, together below 1400.
static inline uint32_t light_pack(uint32_t r, uint32_t g, uint32_t b) {
  return r << 21 | g << 10 | b >> 1;
}

static float laser_own(uint32_t t) {
  return -s_side * (cycle(t, 19000) + 0.14f * fsin(cycle(t, 4000)));
}

// Leaves light where beam i has been since the latest frame.
static void laser_paint(int i, float to, float fade, float glow, const Color& c) {
  const float way   = wrap(to - s_la.at[i]) * 2 * kTrail;
  const int   steps = min(kTrail, (int)ceilf(fabsf(way)));
  const int   start = (int)floorf(to * 2 * kTrail), dir = way < 0 ? 1 : -1;
  for (int n = 0; n <= steps; n++) {
    const float     age   = steps ? min(1.0f, n / fabsf(way)) : 0;
    const float     light = 128 * glow * (1 - age * (1 - fade));
    uint16_t* const left  = s_mem.laser.left[(start + dir * n) & (kTrail - 1)];
    // The latest beam wins: mixed colors would turn gray when it spins fast.
    if (max(left[0], max(left[1], left[2])) > (int32_t)(kLaserLight * light)) continue;
    left[0] = (uint16_t)(c.r * light);
    left[1] = (uint16_t)(c.g * light);
    left[2] = (uint16_t)(c.b * light);
  }
}

// A drop pushes it as hard as a hand can. So fast, single beams would flicker: the fan opens to a
// wheel whose neon colors are all equally bright, so that only the colors move. When it rolls out,
// the beams come back. Checked by make -C sim check-dance.
static constexpr float kPushTurns = 4.5f, kPushS = 3;  // half turns: the same beams

static void laser_begin(const FxFrame& f) {
  const float turns  = drop_part(f, kPushTurns, 0.5f);
  const float left   = f.drop_s < kPushS ? 1 - f.drop_s / kPushS : 0;
  const float speed  = 3 * turns / kPushS * left * left;  // turns per second, of drop_turn()
  const float blur   = smooth(0.05f, 0.3f, speed) * smooth(0, 0.1f, f.drop_s);
  if (!s_la.ready) {
    s_la.ready = true;
    for (int i = 0; i < 256; i++) {
      const float d = i / 239.0f;
      s_la.glow[i]  = (uint8_t)(255 * clamp01(1 - smooth(0.014f, 0.045f, d) + 0.30f * expf(-d * 13)));
    }
  }
  const int32_t ms    = (int32_t)(f.t - s_la.t);
  const bool    fresh = !s_la.running || ms < 0 || ms > 1000;  // or the clock was set
  const float   fade  = fresh ? 0 : expf(-ms / (kTrailMs + (3500 - kTrailMs) * blur));
  const int32_t keep  = (int32_t)(fade * 65536);
  s_la.t = f.t;
  s_la.running = true;
  for (auto& left : s_mem.laser.left) {
    for (uint16_t& c : left) c = (uint16_t)(c * keep >> 16);
  }

  static const float kFan[8] = {0.6f, -1, 0.75f, -0.5f, 0.6f, -1, 0.4f, -0.9f};  // bars of a phrase
  const uint32_t bar = f.song % 2000;
  const float own  = kFan[f.song / 2000 % 8] * smooth(0, 450, bar) * (1 - landing(f.song, 2000, 700)) *
                     (0.9f + 0.1f * fsin(bar / 1000.0f)) / kBeams;
  const float fan  = own + (1.0f / kBeams - own) * blur;
  const float base = -spin_angle(f.t, laser_own, true, 6) + s_side * drop_turn(f, turns, kPushS);
  for (int i = 0; i < kBeams; i++) {
    const float a = base + s_side * fan * 0.5f * (i - kBeams / 2);
    s_la.sn[i]    = (int32_t)lroundf(sinf(a * 2 * kPi) * 16384);
    s_la.cs[i]    = (int32_t)lroundf(cosf(a * 2 * kPi) * 16384);
    Color c = hsv(i / (float)kBeams + stepped(f.song, 2000, 200, 8), 0.95f, kLaserLight);
    if (blur > 0) c = mix(c, hsv(0.24f + 0.065f * i, 1, kLaserLight), blur);  // from lime to cyan
    const float   lit = 1 - 0.92f * blur;
    const int32_t red = (int32_t)(c.r * lit), green = (int32_t)(c.g * lit), blue = (int32_t)(c.b * lit);
    for (int d = 0; d < 256; d++) {
      const int32_t l = s_la.glow[d];
      s_mem.laser.beam[i][d] = light_pack(l * red >> 8, l * green >> 8, l * blue >> 8);
    }
    if (fresh) s_la.at[i] = a;
    laser_paint(i, a, fade, kTrailGlow + (0.65f - kTrailGlow) * blur, c);
    s_la.at[i] = a;
  }

  // Slightly smoothed: the light must not end in a hard line in the middle of the beam.
  for (int i = 0; i < kTrail; i++) {
    int32_t sum[3];
    for (int c = 0; c < 3; c++) {
      const auto at = [&](int n) { return (int32_t)s_mem.laser.left[(i + n) & (kTrail - 1)][c]; };
      sum[c] = (at(-2) + at(2) + 2 * (at(-1) + at(1)) + 3 * at(0)) / (9 * 128);
    }
    s_mem.laser.smear[i] = light_pack(sum[0], sum[1], sum[2]);
  }
}

static inline uint16_t laser_mix(uint32_t beams, int32_t r, int32_t a) {
  const uint32_t sum  = beams + s_mem.laser.smear[(a >> 2) & (kTrail - 1)];
  const int32_t  core = r < 130 ? (130 - r) * 4 : 0;
  return rgb((int32_t)(sum >> 21) + core, (int32_t)(sum >> 10 & 2047) + core, (int32_t)(sum & 1023) * 2 + core);
}

static inline uint16_t laser_px(const Px& p) {
  uint32_t sum = 0;
  for (int i = 0; i < kBeams; i++) {
    const int32_t d = (p.x * s_la.sn[i] - p.y * s_la.cs[i]) >> 14;
    sum += s_mem.laser.beam[i][d < 0 ? -d : d];
  }
  return laser_mix(sum, p.r, p.a);
}

// Beam by beam, because along a column the distance grows by the same amount per pixel.
static void laser_column(int sx, int from, int to, uint16_t* out) {
  uint32_t sum[FX_SIZE];  // not in s_mem: the compiler can tell it from the tables
  const int32_t x = 2 * sx - (FX_SIZE - 1), y = (FX_SIZE - 1) - 2 * from;
  memset(sum + from, 0, (to - from) * sizeof(*sum));
  for (int i = 0; i < kBeams; i++) {
    const uint32_t* const beam = s_mem.laser.beam[i];
    const int32_t step = 2 * s_la.cs[i];
    int32_t       at   = x * s_la.sn[i] - y * s_la.cs[i];
    for (int sy = from; sy < to; sy++, at += step) {
      const int32_t d = at >> 14;
      sum[sy] += beam[d < 0 ? -d : d];
    }
  }
  const Polar* const pol = s_polar[(x < 0 ? -x : x) >> 1];
  for (int sy = from; sy < to; sy++) {
    // As in render_column().
    const Polar& q = pol[sy < HALF ? HALF - 1 - sy : sy - HALF];
    const int32_t a = x < 0 ? 2048 - q.a : q.a;
    out[sy] = laser_mix(sum[sy], q.r, sy < HALF ? a : -a);
  }
}

// --- Tunnel ----------------------------------------------------------------
// Flight through colored frames, one per beat. Their shape changes on the 1 of every second bar:
// triangle, square, circle, ...

static TunnelTables& s_tu = s_own.tunnel;

static float polygon(int n, int i) {  // i: 0 .. 1023 around the circle
  if (n == 0) return 1;
  const float p = i * n / 1024.0f;
  return fcos((p - floorf(p) - 0.5f) / n);
}

// A drop shoots us through the tunnel. All of it glows in neon: yellow frames on cyan at first,
// then from orange to magenta on blue. They get longer and their edges fray from the speed. Frame
// and gap are always about equally bright, so that it does not flicker.
static void tunnel_warp(const FxFrame& f) {
  static constexpr float kFrames = 24;  // a multiple of 8: then it looks as before
  const float sec = drop_time(f, 3);
  s_tu.warp  = f.drop_s < sec;
  s_tu.scale = 512;
  if (!s_tu.warp) return;
  const float frames = drop_part(f, kFrames, 8);
  const float left  = 1 - f.drop_s / sec;
  const float blaze = smooth(0, 0.06f, f.drop_s) * (1 - smooth(0.72f * sec, sec, f.drop_s));
  s_tu.fly += (int32_t)(1024 * drop_turn(f, frames, sec));
  s_tu.core = (int32_t)(32 * blaze);
  s_tu.scale = (int32_t)(512 * (1 - 0.45f * blaze));
  const float hot = min(1.0f, 1.6f * f.hit);
  auto& w = s_mem.warp;
  for (int i = 0; i < 512; i++) {
    const int   k = i >> 6, in = (i & 63) * 16;
    const float light = (in < 128 ? in / 128.0f : in < 560 ? 1 : in < 624 ? (624 - in) / 64.0f : 0);
    const Color own   = hsv(k / 8.0f + s_tu.hue / 256.0f, 1, light);
    const float shade = fabsf(k / 4.0f - 1);  // 1, .75 .. 0 .. .75
    const Color frame = mix(neon(0.25f + 0.25f * shade), {1, 1, 0}, hot);
    const Color gap   = mix(neon(0.08f * shade), {0, 1, 1}, hot);
    w.sharp[i] = mix(own, mix(gap, frame, light), blaze);
  }
  // As far as it moves within one picture.
  const int   half = min(255, (int)(64 * 0.008f * 3 * frames / sec * left * left));
  const float part = 1.0f / (2 * half + 1);
  Color sum = {0, 0, 0};
  for (int i = -half; i <= half; i++) {
    const Color& c = w.sharp[i & 511];
    sum = {sum.r + c.r, sum.g + c.g, sum.b + c.b};
  }
  for (int i = 0; i < 512; i++) {
    w.look[i] = rgb({sum.r * part, sum.g * part, sum.b * part});
    const Color &in = w.sharp[(i + half + 1) & 511], &out = w.sharp[(i - half) & 511];
    sum = {sum.r + in.r - out.r, sum.g + in.g - out.g, sum.b + in.b - out.b};
  }
  const float deep = 1024 * 0.22f * blaze;
  for (int i = 0; i < 1024; i++) {
    // Two layers of streaks, wide and narrow.
    const int   at = s_side > 0 ? i : 1023 - i;
    const float a = at / 32.0f, b = at / 11.0f;
    const auto  soft = [](float x, int n, uint32_t seed) {
      const int   k = (int)x;
      return rnd(seed + k % n) + (rnd(seed + (k + 1) % n) - rnd(seed + k % n)) * smooth(0, 1, x - k);
    };
    w.jag[i] = (int16_t)(deep * (soft(a, 32, 900) + 0.6f * soft(b, 94, 500) - 0.8f));
  }
}

static void tunnel_begin(const FxFrame& f) {
  static const uint8_t shapes[] = {4, 0, 3, 6, 5, 0};
  const uint32_t n = f.song / 4000;
  const int   from = shapes[n % sizeof(shapes)], to = shapes[(n + 1) % sizeof(shapes)];
  const float m    = landing(f.song, 4000, 1500);
  for (int i = 0; i < 1024; i++) {
    s_tu.shape[i] = (int16_t)(16383 * (polygon(from, i) * (1 - m) + polygon(to, i) * m));
  }
  s_tu.rot   = s_side * turn(f.t, 13000);
  s_tu.twist = (int32_t)(s_side * 330 * fsin(cycle(f.song, 16000)));
  // The colors repeat after 8 frames, so the clock may wrap there.
  s_tu.fly = (int32_t)((uint64_t)(f.t % 4000) * 8192 / 4000);
  s_tu.hue = (uint8_t)(turn(f.t, 21000) >> 4);
  tunnel_warp(f);

  // Made of rubber: the finger pulls a corner out of the frames, and lets it snap back.
  // Going around winds the tunnel up. Holding it stops the flight, and the way that was
  // missed is caught up in one go. late: seconds of flight.
  static float late;
  if (s_hand.fresh || (!s_hand.active && late < 0.01f)) {
    late = 0;
    return;
  }
  if (s_hand.down) late = min(2.4f, late + s_hand.dt * smooth(0, 1, s_hand.pull));
  else late *= expf(-s_hand.dt / 0.7f);
  s_tu.fly += (int32_t)((1 - late / 4) * 8192);
  s_tu.twist += (int32_t)(-s_side * 2600 * soft_limit(1.2f * s_hand.coil));
  s_tu.rot += (int32_t)(s_side * 4096 * s_hand.wind);
  const float far  = sqrtf(s_hand.x * s_hand.x + s_hand.y * s_hand.y);
  const float pull = s_hand.jelly * smooth(0.05f, 0.5f, far) * (0.5f + 0.25f * far);
  // Angles in the shape table turn along with the frames.
  const float at = atan2f(-s_hand.y, s_hand.x * s_side) / (2 * kPi) + s_tu.rot / 4096.0f;
  for (int i = 0; i < 1024; i++) {
    const float off  = wrap(i / 1024.0f - at) / 0.085f;
    const float bump = pull / (1 + off * off);
    // Never more than 1, or the lookups in tunnel_px() would leave their table.
    s_tu.shape[i] = (int16_t)min(16383.0f, s_tu.shape[i] * (1 - bump));
  }
}

static inline uint16_t tunnel_px(const Px& p) {
  const int32_t lr = s_log[p.r];
  const int32_t a  = p.a + s_tu.rot + (lr * s_tu.twist >> 10);
  const int32_t d  = p.r * s_tu.shape[(a >> 2) & 1023] >> 14;
  const int32_t z  = (s_log[d] * s_tu.scale >> 8) - s_tu.fly;  // 1024 per frame
  const int32_t in = z & 1023;
  if (s_tu.warp) {
    const uint16_t c = s_mem.warp.look[((z + s_mem.warp.jag[(a >> 2) & 1023]) & 8191) >> 4];
    return d < 300 ? dim(c, s_tu.core + (32 - s_tu.core) * d / 300) : c;
  }
  int32_t light = in < 128 ? in >> 2 : (in < 560 ? 32 : (in < 624 ? (624 - in) >> 1 : 0));
  if (light == 0) return 0;
  if (d < 300) light = light * d / 300;
  return dim(s_hue[(uint8_t)((z >> 10) * 32 + s_tu.hue)], light);
}

// --- Hypno spiral ----------------------------------------------------------
// Both eyes turn against each other, slow down and change direction: for two of eight bars it runs
// backwards. The change is on the 1 of a bar.

static struct {
  int32_t  phase, wave;
  uint16_t arm[129];
  uint16_t dark;
  int32_t  core;
  int32_t  tight;          // 256 * turns of the spiral
  bool     dent;           // s_mem.dent is in use
  int32_t  dentX, dentY;
} s_hy;

// At the drop it blazes in white and yellow and spins as if somebody had pushed it hard. While it
// is fast, arms and gaps are pink and blue: far apart as colors but equally bright, so that it
// does not flicker.
static void hypno_begin(const FxFrame& f) {
  static constexpr float kPush = 16, kPushS = 5;  // half turns
  const float left = f.drop_s < kPushS ? 1 - f.drop_s / kPushS : 0;
  const float push = drop_part(f, kPush);
  const float fast = smooth(0.3f, 1.2f, 3 * push / kPushS * left * left);
  const float hit  = min(1.0f, 1.3f * f.hit);
  s_hy.phase = (int32_t)(4096 * (cycle(f.t, 2000) + 1.8f * fsin(cycle(f.t, 16000)) + drop_turn(f, push, kPushS)));
  s_hy.wave  = turn(f.t, 2000);
  const float h = cycle(f.t, 26000);
  for (int i = 0; i <= 128; i++) {
    const Color own = hsv(h + i * 0.0022f, 0.97f, 1);
    s_hy.arm[i] = rgb(mix(mix(own, {1, 0.2f, 0.7f}, fast), {1, 1, 1}, hit));
  }
  s_hy.dark = rgb(mix(mix(hsv(h + 0.5f, 1, 0.13f), {0.05f, 0.52f, 1}, fast), {1, 1, 0}, hit));
  s_hy.core = 60 + (int32_t)(18 * fsin(cycle(f.t, 1000)) + 260 * f.hit);

  // Going around winds the spiral up or opens it until it runs the other way. The finger
  // presses a dent that the arms bend around, and tapping sends out a ring.
  s_hy.tight = 6 * 256;
  s_hy.dent  = s_hand.active;
  if (!s_hand.active) return;
  s_hy.tight += (int32_t)(256 * 9 * soft_limit(1.1f * s_hand.coil));
  s_hy.phase -= (int32_t)(8192 * s_hand.wind);
  s_hy.dentX = (int32_t)(240 * s_hand.x * s_side);
  s_hy.dentY = (int32_t)(-240 * s_hand.y);
  const float deep = 3300 * s_hand.jelly * (1 + 0.8f * s_hand.charge);
  const float ring = 30 + 400 * s_hand.ring;  // same units as x and y
  const float high = 1900 * s_hand.ringPower * smooth(1.0f, 0.2f, s_hand.ring);
  int16_t before = 0;
  for (int i = 0; i <= HYPNO_DENT / 4; i++) {
    const float d2 = i * 512.0f, q = d2 / (92 * 92), off = (sqrtf(d2) - ring) / 45;
    const int16_t v = (int16_t)(deep / ((1 + q) * (1 + q)) + high / (1 + off * off * off * off));
    for (int k = 0; i && k < 4; k++) s_mem.dent[i * 4 - 4 + k] = (int16_t)(before + (v - before) * k / 4);
    before = v;
  }
}

static inline uint16_t hypno_px(const Px& p) {
  if (p.r < s_hy.core) return 0xFFFF;
  const int32_t bulge = isin(p.r * 5 - s_hy.wave) >> 6;
  int32_t       ph    = p.a * 2 * s_side + (s_log[p.r] * s_hy.tight >> 8) - s_hy.phase + bulge;
  if (s_hy.dent) {
    const int32_t dx = p.x - s_hy.dentX, dy = p.y - s_hy.dentY;
    const int32_t i  = (dx * dx + dy * dy) >> 7;
    ph += s_mem.dent[i < HYPNO_DENT ? i : HYPNO_DENT - 1];
  }
  ph &= 4095;
  // Soft edges, about two pixels wide in the outer half.
  int32_t m = ph < 2048 ? ph : 4096 - ph;  // 0 .. 2048
  m         = clampi((m - 1024 + 64) >> 2, 0, 32);
  return mix(s_hy.dark, s_hy.arm[p.r >> 3], m);
}

// --- Grin ------------------------------------------------------------------
// A Cheshire cat mouth with fangs. The fur stripes fade away until only the grin
// is left; in every fourth bar it laughs.

static GrinTables& s_gr = s_own.grin;

static void grin_begin(const FxFrame& f) {
  const float laugh = planned(f.song, 8000, 6000, 2000);
  float       open  = 0.10f + 0.10f * fsin(cycle(f.t, 4000));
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
  uint16_t ring[128];  // around it, by distance
  int32_t  beyond;     // distance per pixel outside of the table, * 256; only for the shock wave
} s_sy = {-1, 0, -1, 0, 0, 0, 0, {}, 0};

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

// The coin in the hand. Its place is counted in half turns: at every whole number a symbol
// faces us, in between it is edge-on. Wiping turns it, tapping flips it into the air.
// Afterwards it stays on its symbol until the next flip it would have made anyway: that one
// leads to the right symbol again, on both displays.
static struct {
  enum { FREE, MOVING, LANDED } state;
  float    at, goal, speed;  // half turns, per second
  float    dx, dy;           // way of the finger until the axis is known
  bool     aimed, tall;      // tall: turns head over heels instead of sideways
  float    toss;             // seconds since it was tapped
  uint32_t slot;             // LANDED: the flip that ends it
} s_coin;

// flips, flip: what the coin does by itself, whole and in progress
static void coin_step(uint32_t flips, float flip) {
  const Hand& h = s_hand;
  if (h.fresh) s_coin = {};
  if (h.came) {
    if (s_coin.state != s_coin.MOVING) {
      if (s_coin.state == s_coin.FREE) {
        s_coin.at   = flips % 4 + flip;
        s_coin.tall = false;
      } else if (flips == s_coin.slot && flip > 0) {  // caught while it leaves
        s_coin.at += flip;
        s_coin.tall = false;
      }
      s_coin.speed = 0;
    }
    s_coin.state = s_coin.MOVING;
    s_coin.goal  = s_coin.at;
    s_coin.toss  = 100;
    s_coin.dx = s_coin.dy = 0;
    s_coin.aimed = false;
  }
  if (s_coin.state == s_coin.LANDED) {
    if ((int32_t)(flips - s_coin.slot) > 0 || (flips == s_coin.slot && flip >= 0.5f)) s_coin.state = s_coin.FREE;
  }
  if (s_coin.state != s_coin.MOVING) return;

  constexpr float kWay = 1.6f;  // half turns per radius of the glass
  // Every half turn is a flash of the whole eye: never more than three per second.
  constexpr float kFastest = 2.5f;
  if (h.down) {
    const float mx = h.x - h.fromX, my = h.y - h.fromY;
    if (!s_coin.aimed) {
      s_coin.dx += mx;
      s_coin.dy += my;
      if (s_coin.dx * s_coin.dx + s_coin.dy * s_coin.dy > 0.006f) {
        s_coin.aimed = true;
        // Turning about another axis is only possible while the symbol faces us.
        if (fabsf(s_coin.at - roundf(s_coin.at)) < 0.15f) s_coin.tall = fabsf(s_coin.dy) > fabsf(s_coin.dx);
        s_coin.goal += kWay * (s_coin.tall ? -s_coin.dy : s_coin.dx);
      }
    } else {
      s_coin.goal += kWay * (s_coin.tall ? -my : mx);
    }
    s_coin.goal = min(s_coin.at + 1.5f, max(s_coin.at - 1.5f, s_coin.goal));
  } else if (h.left) {
    if (h.tapped()) {
      if (fabsf(s_coin.at - roundf(s_coin.at)) < 0.15f) s_coin.tall = true;
      s_coin.goal = roundf(s_coin.at) + 2 + (hash32(flips) & 1);
      s_coin.toss = 0;
    } else {
      const float v = kWay * (s_coin.tall ? -h.vy : h.vx);
      s_coin.goal = roundf(s_coin.goal + min(4.0f, max(-4.0f, v * 0.7f)));
    }
  }
  s_coin.toss += h.dt;
  const float want = (s_coin.goal - s_coin.at) * (h.down ? 14 : 4);
  s_coin.speed += (min(kFastest, max(-kFastest, want)) - s_coin.speed) * (1 - expf(-h.dt / 0.05f));
  s_coin.at += s_coin.speed * h.dt;
  if (!h.down && fabsf(s_coin.goal - s_coin.at) < 0.01f && fabsf(s_coin.speed) < 0.1f) {
    s_coin.at    = s_coin.goal;
    s_coin.speed = 0;
    s_coin.state = s_coin.LANDED;
    s_coin.slot  = flips + (flip > 0 ? 1 : 0);
  }
}

static void symbols_begin(const FxFrame& f) {
  static const uint16_t colors[] = {0xF80B, 0x1F1F, 0xFBC1, 0xFF20};
  const uint32_t slot = 4000;
  const float    in   = cycle(f.song, slot);
  // One flip per slot, every two bars; the new symbol lands on the 1. The picture changes while
  // it is edge-on.
  const float flip = smooth(0.80f, 1, in);
  int         n    = (int)((f.song / slot + (flip >= 0.5f ? 1 : 0)) % 4);
  int         next = (n + 1) % 4, columns = 4;  // a few per frame, so that no frame is slow
  coin_step(f.song / slot, flip);
  if (s_coin.state != s_coin.FREE) {
    const int side = (int)floorf(s_coin.at + 0.5f);
    if (s_coin.state == s_coin.MOVING) {
      const float ahead = fabsf(s_coin.speed) > 0.3f ? s_coin.speed : s_coin.at - side;
      next    = (side + (ahead < 0 ? -1 : 1)) & 3;
      columns = 12;
    } else {
      next = (int)((s_coin.slot + 1) % 4);
    }
    n = side & 3;
  }
  if (s_sy.loaded != n) {
    symbols_prepare(n, HALF);  // usually done already
    s_sy.show   = !s_sy.show;
    s_sy.loaded = n;
  }
  if (next != n) symbols_prepare(next, columns);
  float pulse = 0.86f + 0.06f * fsin(cycle(f.t, 2000));
  float wide  = max(0.03f, fabsf(fcos(flip * 0.5f))), tall = 1;
  // At the drop it jumps at us, white, and sends out a shock wave of neon rings.
  const float age = f.drop_s, jump = age < 0.7f ? f.force * smooth(0, 0.1f, age) * (1 - smooth(0.15f, 0.7f, age)) : 0;
  // Then it springs back and leaves room for the rings.
  const float back = age < 3 ? f.force * smooth(0.2f, 0.7f, age) * (1 - smooth(1.4f, 3, age)) : 0;
  pulse *= 1 + 0.4f * jump - 0.3f * back;
  if (s_coin.state == s_coin.FREE) wide += (1 - wide) * min(1.0f, 2 * max(jump, back));  // never edge-on now
  if (s_hand.active) pulse *= 1 - 0.09f * s_hand.jelly;  // gives way under the finger
  if (s_coin.state == s_coin.MOVING) {
    wide = max(0.03f, fabsf(fcos(s_coin.at * 0.5f)));
    if (s_coin.tall) {
      tall = wide;
      wide = 1;
    }
    if (s_coin.toss < 1.2f) pulse *= 1 + 0.22f * fsin(s_coin.toss / 2.4f);  // towards us and back
  } else if (s_coin.state == s_coin.LANDED && f.song / slot != s_coin.slot) {
    wide = 1;  // it landed in the middle of a flip, which is left out
  }
  s_sy.ix     = (int32_t)(1024 / (pulse * wide));
  s_sy.iy     = (int32_t)(1024 / (pulse * tall));
  s_sy.color  = mix(colors[n], 0xFFFF, (int32_t)(32 * min(1.0f, 1.5f * jump)));
  // Rings running outwards. Behind the front of the wave the gaps glow as well, all equally bright:
  // so fast, black ones would flicker.
  static constexpr float kWaveS = 3.2f, kFrontS = 0.45f;
  const int32_t ripple = turn(f.t, 2000) * 40 / 4096 + (int32_t)(40 * drop_turn(f, drop_part(f, 9), kWaveS)) % 40;
  const float   glow   = age < kWaveS ? (0.5f + 0.5f * f.force) * (1 - smooth(1.4f, kWaveS, age)) : 0;
  const float   front  = 150 * age / kFrontS, hue = cycle(f.t, 5000);
  s_sy.beyond = (int32_t)(400 * glow);
  for (int d = 3; d < 128; d++) {
    const bool gap = (uint32_t)(d - ripple + 400) % 40 >= 20;
    uint16_t   c   = gap ? 0 : dim(colors[n], 11 - (d >> 4));
    if (glow > 0 && d < front) {
      const float hot = age < kFrontS ? smooth(30, 0, front - d) : 0;  // the front itself is white
      const Color neo = mix(neon_wheel(hue - d / 260.0f + (gap ? 0.45f : 0)), {1, 1, 1}, hot);
      c = mix(c, rgb(neo), (int32_t)(32 * glow));
    }
    s_sy.ring[d] = c;
  }
}

static inline uint16_t symbols_px(const Px& p) {
  const int32_t ax = (p.x < 0 ? -p.x : p.x) * s_sy.ix >> 11;
  const int32_t sy = HALF - ((p.y * s_sy.iy + 1024) >> 11);
  int32_t       d  = s_mem.sdf[s_sy.show][ax < HALF ? ax : HALF - 1][clampi(sy, 0, FX_SIZE - 1)];
  if (s_sy.beyond) {
    const int32_t out = max((int32_t)0, ax - (HALF - 1)) + max((int32_t)0, max(-sy, sy - (FX_SIZE - 1)));
    d = min((int32_t)127, d + (out * s_sy.beyond >> 8));
  }
  if (d <= -2) return s_sy.color;
  if (d < 3) return dim(s_sy.color, (3 - d) * 6);
  return s_sy.ring[d];
}

// --- Kaleidoscope ----------------------------------------------------------
// Only one of twelve mirrored wedges is computed, the rest are reflections. Every four bars the
// pieces tumble into another pattern.

static KaleidoTables& s_ka = s_own.kaleido;

static void kaleido_begin(const FxFrame& f) {
  if (!s_ka.ready) {
    s_ka.ready = true;
    for (int i = 0; i < 1024; i++) {
      const float p = i * 6 / 1024.0f;
      s_ka.wedge[i] = (uint8_t)min(63.0f, fabsf((p - floorf(p)) * 2 - 1) * 64);
    }
  }
  // At the drop all of it glows in neon, also what is dark otherwise, and it gets a hard push: it
  // whirls, the pieces tumble through all patterns, and it rolls out.
  static constexpr float kBurstS = 3.4f;
  const float blaze = f.drop_s < kBurstS ? f.force * smooth(0, 0.06f, f.drop_s) * (1 - smooth(1.7f, kBurstS, f.drop_s)) : 0;
  const float burst = drop_swell(f, kBurstS);
  s_ka.rot = s_side * (turn(f.t, 29000) + (int32_t)(4096 * drop_turn(f, drop_part(f, 3, 1 / 6.0f), kBurstS)));

  float ox = 0.42f + 0.13f * fsin(cycle(f.t, 17000)) + 0.08f * burst;
  float oy = 0.24f + 0.09f * fsin(cycle(f.t, 11300));
  float fold = cycle(f.t, 53000) + stepped(f.song, 8000, 700, 8) + (f.force < 1 ? 0 : drop_turn(f, 1, kBurstS)), wide = 0.68f * (1 - 0.45f * burst), ring = -1, glow = 0;
  if (s_hand.active) {
    // Like the real thing: turning it makes the pieces fall into another pattern. The
    // finger also moves the mirrors, two fingers zoom, and tapping sends out a ring.
    const float pull = s_hand.jelly;
    s_ka.rot += (int32_t)(s_side * 4096 * s_hand.wind);
    fold += 0.35f * s_hand.coil + 0.03f * pull * s_hand.charge;
    ox += 0.16f * pull * s_hand.x;
    oy += 0.16f * pull * s_hand.y;
    wide *= exp2f(-0.8f * s_hand.zoom) * (1 - 0.25f * s_hand.charge * smooth(0, 1, s_hand.pull));
    ring = s_hand.ring * 1.6f;
    glow = 0.8f * s_hand.ringPower * smooth(1.3f, 0.9f, ring);
  }
  const float cs = fcos(fold), sn = fsin(fold);
  const float flow = cycle(f.t, 2000) + drop_turn(f, drop_part(f, 3), kBurstS), hue = cycle(f.t, 14000);
  uint16_t palette[256];
  for (int i = 0; i < 256; i++) {
    Color c = hsv(hue + i / 256.0f, 0.92f, 1);
    if (blaze > 0) c = mix(c, neon_wheel(hue + 3 * i / 256.0f), blaze);
    palette[i] = rgb(c);
  }
  for (int i = 0; i < 64; i++) {
    const float a = (i + 0.5f) / 64 / 12, ca = fcos(a), sa = fsin(a);
    for (int j = 0; j < 128; j++) {
      const float r = (j + 0.5f) / 128 * wide;
      float       x = ca * r, y = sa * r;
      for (int k = 0; k < 4; k++) {
        x = fabsf(x) * 1.45f - ox;
        y = fabsf(y) * 1.45f - oy;
        const float nx = cs * x - sn * y;
        y              = sn * x + cs * y;
        x              = nx;
      }
      const float l = sqrtf(x * x + y * y);
      float       w = 0.5f + 0.5f * fsin(l * 1.43f - flow);
      if (glow > 0) {
        const float off = (j / 128.0f - ring) / 0.12f;
        w = min(1.0f, w + glow / (1 + off * off * off * off));
      }
      s_mem.wedge[i][j] = dim(palette[(int)(l * 200 + r * 190) & 255], (uint32_t)(3 + 29 * max(w * w, blaze)));
    }
  }
}

static inline uint16_t kaleido_px(const Px& p) {
  return s_mem.wedge[s_ka.wedge[((p.a + s_ka.rot) >> 2) & 1023]][p.r >> 3];
}

// --- Glitter foil ----------------------------------------------------------
// Used by the record and the sticker. Every flake has one of 256 random tilts,
// which decides when it lights up.

static GlitterTables& s_gt = s_own.foil.glitter;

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
// Turns once per bar (30 rpm without music) and can be scratched. The label is the Grinsekatze sticker: the logo (data/logo.h, made by
// tools/make_logo.py) on glitter foil. In every fourth bar someone scratches,
// back and forth on each beat.

static VinylTables& s_vi = s_own.foil.vinyl;

enum LogoMaterial { LOGO_FOIL, LOGO_FUR, LOGO_EAR, LOGO_EYE, LOGO_GRIN };
static constexpr uint16_t kLogoFur = 0xB29F, kLogoEar = 0xFA9E, kLogoEye = 0xF749;
static constexpr int kLogoHalf = LOGO_SIZE / 2;
static constexpr int kLabelR   = kLogoHalf * 1024 / FX_SIZE;  // as Px::r

static float vinyl_own(uint32_t t) { return cycle(t, 2000); }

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

  const float scratch = planned(f.song, 8000, 6000, 2000);
  // Not while the record is turned by hand, and not from the middle of a scratch.
  if (s_sp.mode != SPIN_OFF) s_vi.quiet = true;
  else if (scratch < 0) s_vi.quiet = false;
  if (scratch >= 0 && !s_vi.quiet) {
    const float env = smooth(0, 0.15f, scratch) * (1 - smooth(0.8f, 1, scratch));
    angle += env * 0.17f * fsin(scratch * 4);
    s_sp.shown = angle;
  }
  angle += drop_turn(f, drop_part(f, 2), 3.5f);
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

static AcidTables& s_ac = s_own.acid;

// glow: 0 = its own colors, dark, green and pink. 1 = neon that is about equally bright, for when
// it gets stirred. hot: even brighter, yellow and cyan.
static void acid_colors(float glow, float hot) {
  const Color dark  = mix({0.06f, 0, 0.22f}, mix({0, 0.6f, 1}, {0, 1, 1}, hot), glow);
  const Color green = mix({0.55f, 1, 0}, mix({0.75f, 1, 0}, {1, 1, 1}, hot), glow);
  const Color pink  = mix({1, 0.10f, 0.70f}, mix({1, 0.3f, 0.9f}, {0.9f, 1, 0}, hot), glow);
  for (int i = 0; i < 1024; i++) {
    const float k = 0.5f + 0.5f * fsin(i / 1024.0f);
    const float g = smooth(0.28f, 0.52f, k), m = smooth(0.66f, 0.86f, k);
    s_ac.palette[i] = rgb(mix(mix(dark, green, g), pink, m));
  }
}

static void acid_begin(const FxFrame& f) {
  static constexpr float kStirS = 4;
  const bool stirred = f.drop_s < kStirS;
  if (!s_ac.ready || stirred || s_ac.stirred) {
    s_ac.ready   = true;
    s_ac.stirred = stirred;
    if (stirred) {
      acid_colors(f.force * smooth(0, 0.06f, f.drop_s) * (1 - smooth(0.6f * kStirS, kStirS, f.drop_s)), min(1.0f, 1.6f * f.hit));
    } else acid_colors(0, 0);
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
  // The finger wipes through the liquid. Held still, it sinks in and makes rings.
  Fluid& fluid = s_mem.acid.fluid;
  if (s_first) fluid.reset();  // the memory was somebody else's
  fluid.step(s_hand);
  const float   cell  = (Fluid::N - 1) / (float)HALF;           // per step of i, j
  const float   shift = 65536 * 3.0f / 2 / HALF * 2 / cell;     // back from cells to x, y
  const int32_t press = (int32_t)(620 * s_hand.jelly * (0.35f + s_hand.charge + s_hand.burst));
  // At the drop somebody stirs it hard: the middle whirls first and the rim follows, so that
  // everything winds up to a spiral. In the end all of it has made the same whole turns.
  // A small one only winds up the middle a little, and it runs back.
  if (stirred) for (int i = 0; i < (int)(sizeof(s_mem.acid.stir) / sizeof(*s_mem.acid.stir)); i++) {
    const float r = sqrtf(i * 32.0f / (HALF * HALF * 1.08f));
    const float a = s_side * (f.force < 1 ? 0.8f * drop_swell(f, 3) * (1 - r) : drop_turn(f, 4, 1.6f + (kStirS - 1.6f) * r));
    s_mem.acid.stir[i][0] = (int16_t)(16383 * fcos(a));
    s_mem.acid.stir[i][1] = (int16_t)(16383 * fsin(a));
  }
  const int32_t handX = (int32_t)(HALF * s_hand.x * s_side), handY = (int32_t)(-HALF * s_hand.y);
  for (int i = 0; i <= HALF; i++) {
    const int32_t cx = i * 2 - HALF;
    for (int j = 0; j <= HALF; j++) {
      const int32_t cy = HALF - j * 2;
      if (cx * cx + cy * cy > HALF * HALF * 27 / 25) continue;
      int32_t x = cx * (65536 * 3 / 2 / HALF), y = cy * (65536 * 3 / 2 / HALF);
      if (fluid.moving) {
        const float gx = (s_side > 0 ? i : HALF - i) * cell, gy = j * cell;
        x += (int32_t)(Fluid::at(fluid.dx, gx, gy) * shift) * s_side;
        y -= (int32_t)(Fluid::at(fluid.dy, gx, gy) * shift);
      }
      if (stirred) {
        const int16_t* const turned = s_mem.acid.stir[(cx * cx + cy * cy) >> 5];
        const int32_t x0 = x >> 2, y0 = y >> 2;  // else it would not fit
        x = (x0 * turned[0] - y0 * turned[1]) >> 12;
        y = (x0 * turned[1] + y0 * turned[0]) >> 12;
      }
      int32_t dent = 0;
      if (press) {
        const int32_t dx = cx - handX, dy = cy - handY;
        dent = press * 900 / (900 + dx * dx + dy * dy);
      }
      for (int k = 0; k < 4; k++) {
        x += amp[k] * s_sin[((y * freq[k] >> 18) + px[k]) & 1023] >> 14;
        y += amp[k] * s_sin[((x * freq[k] >> 18) + py[k]) & 1023] >> 14;
      }
      s_mem.acid.field[i][j] = (int16_t)(((x * 983 + y * 655) >> 17) + drift + dent);
    }
  }
}

static inline uint16_t acid_px(const Px& p) {
  const int       i = p.sx >> 1, j = p.sy >> 1;
  const auto&     field = s_mem.acid.field;
  const int32_t   a = field[i][j], b = field[i][j + (p.sy & 1)];
  const int32_t   c = field[i + (p.sx & 1)][j], d = field[i + (p.sx & 1)][j + (p.sy & 1)];
  return s_ac.palette[((a + b + c + d) >> 2) & 1023];
}

// --- Sticker ---------------------------------------------------------------
// The whole logo on glitter foil, or on black with only the grin glittering. It turns up
// to about three times to either side, stops upright, sideways, upside down or anywhere,
// winks once and goes on. Every turn is random anew: both displays the same way, or
// mirrored. The pupils follow the shared gaze, the lids blink, and stars flare up on the
// glitter. It can be turned by touch, then the displays always mirror each other.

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
  return n * 6000 + (rnd(n * 8 + 1) < 0.5f ? 0 : 2000);  // on the 1 of a bar
}
static float sticker_stop_angle(uint32_t n) {  // turns
  const float kind = rnd(n * 8 + 2);
  if (kind < 0.35f) return 0;                        // upright
  if (kind < 0.55f) return 0.5f;                     // upside down
  if (kind < 0.75f) return kind < 0.65f ? 0.25f : 0.75f;  // sideways
  return rnd(n * 8 + 3);
}

// The turn that ends at stop n: do both displays go the same way? Otherwise mirrored.
static bool sticker_same_way(uint32_t n) { return rnd(n * 8 + 7) < 0.5f; }
// Where this display stops. The right one leads, the left one ends in the same or in the
// mirrored position.
static float sticker_side_angle(uint32_t n) {
  const float angle = sticker_stop_angle(n);
  return s_side < 0 && !sticker_same_way(n) ? -angle : angle;
}
// Part of a turn from one angle to the other in direction dir, 0 .. 1.
static float sticker_part(float from, float to, float dir) {
  const float way = (to - from) * dir;
  return way - floorf(way);
}

struct StickerPose {
  float turns;    // of this display, > 0: clockwise
  float shut;     // winking eye: 0 = open, 1 = closed
  bool  other;    // which one winks
};
static StickerPose sticker_pose(uint32_t t) {
  uint32_t n = t / 6000;
  if (n && t < sticker_stop_time(n)) n--;
  const uint32_t in   = max((int32_t)0, (int32_t)(t - sticker_stop_time(n)));  // the first may come later
  const uint32_t len  = sticker_stop_time(n + 1) - sticker_stop_time(n);  // 2, 3 or 4 bars
  const uint32_t rest = 1500;  // starts with beat 4
  float          dir  = rnd(n * 8 + 4) < 0.5f ? -1 : 1;

  float way = sticker_part(sticker_stop_angle(n), sticker_stop_angle(n + 1), dir);
  // Whole turns on top, as many as the time allows.
  way += min(3.0f, floorf(rnd(n * 8 + 5) * ((len - rest) * 0.0005f + 0.7f)));
  if (way < 0.2f) way += 1;

  const float from = sticker_side_angle(n);
  if (s_side < 0) {
    if (!sticker_same_way(n + 1)) dir = -dir;
    // After a change between same and mirrored the left display starts from another angle.
    // It goes about as far as the right one (less than a turn off) and arrives with it.
    const float part = sticker_part(from, sticker_side_angle(n + 1), dir);
    way = part + floorf(way - part + 0.5f);
    if (way < 0.2f) way += 1;
  }

  StickerPose p;
  p.turns = from + dir * way * smooth(rest, len, in);
  p.shut  = smooth(400, 550, in) * (1 - smooth(950, 1150, in));
  p.other = rnd(n * 8 + 6) < 0.5f;
  return p;
}

static float sticker_own(uint32_t t) { return sticker_pose(t).turns; }

static uint32_t sticker_next_stop(uint32_t t) {
  uint32_t n = t / 6000;
  while (sticker_stop_time(n) < t) n++;
  return sticker_stop_time(n);
}

static void sticker_prepare(void) {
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
}

// Lids and pupils. open: left and right eye of the cat, 0 .. 1; pupil: size, 1 = as in the logo.
static void sticker_eyes(const FxFrame& f, float open_left, float open_right, float pupil) {
  for (int sx = 0; sx < FX_SIZE; sx++) {
    if (s_st.top[sx] == 255) continue;
    const float open = f.open / 256.0f * (sx < HALF ? open_left : open_right);
    const float top = s_st.top[sx] - 2, bottom = s_st.bottom[sx] + 1;
    s_st.lid[sx] = (int16_t)((bottom + (top - bottom) * open) * 16);
  }

  const float gx = -(f.gazeX - 512) * 4.5f / 512, gy = -(f.gazeY - 512) * 2.0f / 512;
  const float w  = LOGO_PUPIL_W * pupil;
  s_st.kx = (int32_t)(65536 / (w * w));
  s_st.ky = (int32_t)(65536 / (LOGO_PUPIL_H * LOGO_PUPIL_H));
  s_st.py = (int32_t)((LOGO_PUPIL_Y + gy) * 16);
  s_st.gy = (int32_t)((LOGO_GLINT_Y + gy * 0.3f) * 16);
  for (int i = 0; i < 2; i++) {
    s_st.px[i] = (int32_t)(((i ? LOGO_MIRROR - LOGO_PUPIL_X : LOGO_PUPIL_X) + gx) * 16);
    s_st.gx[i] = (int32_t)(((i ? LOGO_MIRROR - LOGO_GLINT_X : LOGO_GLINT_X) + gx * 0.3f) * 16);
  }
}

static void sticker_begin(const FxFrame& f, bool black) {
  sticker_prepare();
  const StickerPose pose  = sticker_pose(f.t);
  // At a drop it gets a hard push, under the strobe of stage.cpp. A small one has no strobe
  // to hide the flicker, so it only turns once, the faster the stronger.
  const float       turns = -spin_angle(f.t, sticker_own, true, 2, sticker_next_stop) -
                            s_side * (f.force < 1 ? drop_turn(f, 1, 4 - 1.2f * f.force) : drop_turn(f, 4, 4));
  s_st.sn = (int32_t)lroundf(sinf(turns * 2 * kPi) * 16384);  // the table would jerk
  s_st.cs = (int32_t)lroundf(cosf(turns * 2 * kPi) * 16384);
  glitter_begin(turns + cycle(f.t, 4000), f.t);
  if (black) memset(s_gt.foil, 0, sizeof(s_gt.foil));

  // Both eyes blink together, but wink one at a time.
  const int winks = (s_side < 0) != pose.other ? 0 : 1;
  const float wink = 1 - pose.shut;
  sticker_eyes(f, winks == 0 ? wink : 1, winks == 1 ? wink : 1, 0.75f + 0.55f * f.pupil / 1024);

  s_st.star = 0;
  const float flare = planned(f.t, 2000, 0, 700);  // on every 1
  if (flare >= 0) {
    // Somewhere on the glitter: try random places until one fits.
    for (uint32_t n = f.t / 2000 * 16, i = 0; i < 16; i++) {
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

// A pixel of the eyes. x, y: position on the logo, 1/16 pixels from the top left.
static inline uint16_t sticker_eye(int32_t x, int32_t y, int sx) {
  const int32_t below = y - s_st.lid[sx];
  if (below < -20) return kLogoFur;
  const int i = sx < HALF ? 0 : 1;
  const int32_t gx = x - s_st.gx[i], gy = y - s_st.gy;
  const int32_t g  = gx * gx + gy * gy;  // 1/256 square pixels
  static constexpr int32_t r1 = (int32_t)(LOGO_GLINT_R * LOGO_GLINT_R * 256);
  static constexpr int32_t r2 = (int32_t)(LOGO_RING_R * LOGO_RING_R * 256);
  uint16_t c;
  if (g < r1) c = 0xFFFF;
  else if (g < r2) c = 0;
  else {
    const int32_t dx = x - s_st.px[i], dy = y - s_st.py;
    const int32_t d  = (dx * dx * s_st.kx + dy * dy * s_st.ky) >> 8;  // 65536 = edge
    c = dim(kLogoEye, clampi((d - 56000) >> 9, 0, 32));
  }
  if (below < 20) c = dim(c, clampi(below - 4, 0, 16) * 2);  // edge of the lid
  return c;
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
    case LOGO_EYE: c = sticker_eye(x, y, sx); break;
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

// --- Trippy sticker --------------------------------------------------------
// The logo as a neon sign that melts, ripples and twists. logo_neon says for every
// pixel how far the next line is, so colors can run along the shape of the cat, and a
// table with one entry per material and distance is all that has to be computed per
// frame. Now and then the cat fades until only eyes and grin are left. A finger
// stirs it: it swirls and melts, and swings like jelly when it is let go.

enum NeonMaterial { NEON_BODY_LINE = LOGO_GRIN + 1, NEON_FACE_LINE, NEON_NOSE };

static TrippyTables& s_tr = s_own.neon.trippy;

// Neon colors, closer together than on a color wheel where that one turns brown when dark.
static uint16_t (&s_neon_color)[8][256] = s_own.neon.color;  // [tint][hue]
static void neon_colors(void) {
  if (s_own.neon.ready) return;
  s_own.neon.ready = true;
  static const uint8_t stop[8][3] = {{255, 20, 140}, {255, 0, 255}, {130, 20, 255}, {20, 90, 255},
                                     {0, 255, 255}, {0, 255, 110}, {190, 255, 0}, {255, 110, 10}};
  for (int i = 0; i < 256; i++) {
    const uint8_t *a = stop[i >> 5], *b = stop[((i >> 5) + 1) & 7];
    int32_t c[3];
    for (int k = 0; k < 3; k++) c[k] = a[k] + (b[k] - a[k]) * (i & 31) / 32;
    for (int tint = 0; tint < 8; tint++) {
      s_neon_color[tint][i] = rgb(c[0] + (255 - c[0]) * tint / 8, c[1] + (255 - c[1]) * tint / 8,
                                c[2] + (255 - c[2]) * tint / 8);
    }
  }
}

// Radius of pupil shape n in direction a (turns), about 1.
static float pupil_shape(int n, float a) {
  const float c = fabsf(fcos(a)), s = fsin(a);
  if (n == 0) return 1 / sqrtf(c * c * 6.5f + s * s * 0.72f);  // slit
  if (n == 2) return 0.92f;                                    // disk
  // The shapes of `symbols`: walk outward until the edge is reached.
  const int symbol = n == 1 ? 2 : n == 3 ? 0 : 1;  // star, heart, X
  float l = 0.05f;
  while (l < 1.2f && symbol_distance(symbol, c * l, s * l) < 0) l += 0.01f;
  return l * 1.35f;
}

static float neon_distance(int step) { return step * 0.5f + step * step * 0.04f; }  // NEON_STEPS

static void trippy_prepare(void) {
  static_assert(LOGO_STICKER_SIZE == FX_SIZE, "tools/make_logo.py: STICKER_SIZE");
  s_tr.ready = true;
  memset(s_tr.top, 255, sizeof(s_tr.top));
  for (int sy = 0; sy < FX_SIZE; sy++) {
    memcpy(s_mem.sticker[sy], logo_neon[FX_SIZE - 1 - sy], FX_SIZE);
    for (int sx = 0; sx < FX_SIZE; sx++) {
      if (s_mem.sticker[sy][sx] >> 5 != LOGO_EYE) continue;
      if (s_tr.top[sx] == 255) s_tr.top[sx] = (uint8_t)sy;
      s_tr.bottom[sx] = (uint8_t)sy;
    }
  }
  for (int i = 0; i < 32; i++) s_tr.away[i] = neon_distance(i);
  for (int n = 0; n < 5; n++) {
    for (int i = 0; i < 256; i++) s_tr.shape[n][i] = (uint8_t)min(255.0f, pupil_shape(n, i / 256.0f) * 128);
  }
  neon_colors();
}

static void trippy_begin(const FxFrame& f) {
  if (!s_tr.ready) trippy_prepare();
  const uint32_t t = f.t;

  // Shape: sways, twists around the middle and ripples; the displays mirror each other.
  const float sway  = 0.035f * fsin(cycle(t, 7300)) + 0.02f * fsin(cycle(t, 11900));
  // Something bigger in the second half of every four bars, over on the 1, in turn: a twist, or
  // only the grin is left.
  const bool  fades = f.song / 8000 & 1;
  const float big   = planned(f.song, 8000, 4000, 4000);
  const float twist = fades ? -1 : big, gone = fades ? big : -1;
  // Winds up to one turn in the middle and back; the edge hardly moves.
  const float swell = drop_swell(f, 2.5f);
  const float wind  = (twist < 0 ? 0 : smooth(0, 0.5f, twist) * (1 - smooth(0.5f, 1, twist))) * (1 - swell) + 0.8f * swell;
  const float curl  = 0.05f * fsin(cycle(t, 9700));
  const Wobble push = wobble(t);
  const float melt  = 0.25f + 0.75f * wander(t, 4700, 301) + 1.5f * push.energy + 1.5f * swell;
  const float breath = 1 + 0.035f * fsin(cycle(t, 4000));
  const float wave  = cycle(t, 4000);
  for (int i = 0; i < 256; i++) {
    const float r = i / 255.0f, in = (1 - r) * (1 - r);
    float a = (sway + curl * (1 - 2 * r) + wind * in) * -s_side - push.swing * (1.1f * in + 0.10f);
    a *= 2 * kPi;
    const float size = breath + 0.055f * melt * fsin(r * 1.6f - wave);
    s_tr.sn[i] = (int16_t)lroundf(sinf(a) * size * 16384);
    s_tr.cs[i] = (int16_t)lroundf(cosf(a) * size * 16384);
  }
  // Melting: waves that run through the picture in four directions.
  const float x0 = cycle(t, 5300), x1 = cycle(t, 3700), y0 = cycle(t, 6100), y1 = cycle(t, 4100);
  const float h0 = cycle(t, 8900), h1 = cycle(t, 7700);
  const float far = 16 * 5.5f * melt, near = 16 * 3.5f * melt;
  for (int i = 0; i < FX_SIZE; i++) {
    const float p = i / (float)FX_SIZE;
    s_tr.bend_x[0][i] = (int16_t)(far * fsin(p * 1.7f + x0));
    s_tr.bend_x[1][i] = (int16_t)(near * fsin(p * 3.1f - x1));
    s_tr.bend_y[0][i] = (int16_t)(far * fsin(p * 1.9f - y0));
    s_tr.bend_y[1][i] = (int16_t)(near * fsin(p * 2.7f + y1));
    s_tr.hue_x[i]     = (uint8_t)(int)(128 + 38 * fsin(p * 0.8f + h0));
    s_tr.hue_y[i]     = (uint8_t)(int)(128 + 38 * fsin(p * 0.9f - h1));
  }

  // Colors. Everything runs through the color wheel, the parts at a distance to each other.
  const float hue  = cycle(t, 12000) + 0.3f * push.energy;
  const float body = gone < 0 ? 1 : 1 - smooth(0.05f, 0.35f, gone) * (1 - smooth(0.7f, 1, gone));
  const float run  = cycle(t, 2000);
  for (int i = 0; i < 256; i++) {
    const float d = s_tr.away[i & 31];
    float h = hue, tint = 0, light = 0;
    switch (i >> 5) {
      case LOGO_FOIL: {  // echoes of the outline that move outward
        const float wave = 0.5f + 0.5f * fsin(d / 13 - run);
        h += 0.45f + d * 0.011f;
        light = body * (0.75f * smooth(5, 0, d) + 0.80f * wave * wave * smooth(62, 8, d));
        break;
      }
      case LOGO_FUR: {
        const float wave = 0.5f + 0.5f * fsin(d / 9 + run);
        h += 0.72f + d * 0.013f;
        light = body * (0.20f + 0.62f * wave * wave + 0.3f * smooth(4, 0, d));
        break;
      }
      case LOGO_EAR: {
        const float wave = 0.5f + 0.5f * fsin(d / 7 - run);
        h += 0.20f + d * 0.03f;
        light = body * (0.35f + 0.6f * wave);
        break;
      }
      case LOGO_GRIN:  // dark next to the lines and between the teeth
        h += 0.10f + d * 0.012f;
        tint  = 3;
        light = 0.10f + 0.90f * smooth(0.6f, 2.6f, d);
        break;
      case NEON_BODY_LINE:
        h += 0.45f;
        tint  = 6 * smooth(1.3f, 0.2f, d);
        light = body;
        break;
      case NEON_FACE_LINE:
        h += 0.95f;
        tint  = 5 * smooth(1.3f, 0.2f, d);
        light = 1;
        break;
      case NEON_NOSE:
        h += 0.55f;
        light = body;
        break;
    }
    s_tr.neon[i] = {(uint8_t)(int)((h - floorf(h)) * 256), (uint8_t)clampi((int)(tint + 0.5f), 0, 7),
                    (uint8_t)clampi((int)(light * 32 + 0.5f), 0, 32)};
  }

  // Pupils: one shape melts into the next, which is there on the 1 of every second bar.
  const uint32_t shape_ms = 4000, n = f.song / shape_ms;
  const int   from = (int)(n % 5), to = (int)((n + 1) % 5);
  const float part = landing(f.song, shape_ms, 1500);
  const float size = 8.2f * (0.88f + 0.24f * f.pupil / 1024) * 16;
  for (int i = 0; i < 256; i++) {
    s_tr.pupil[i] = (uint16_t)(65536 * 128 / (size * (s_tr.shape[from][i] * (1 - part) + s_tr.shape[to][i] * part)));
  }
  const float gx = -(f.gazeX - 512) * 4.0f / 512, gy = -(f.gazeY - 512) * 1.5f / 512;
  const float ex = HALF + (LOGO_PUPIL_X + 1.5f - HALF) * LOGO_NEON_SCALE;
  const float ey = HALF + (LOGO_PUPIL_Y - 5.0f - HALF) * LOGO_NEON_SCALE;
  const float mirror = HALF + (LOGO_MIRROR - LOGO_PUPIL_X - 1.5f - HALF) * LOGO_NEON_SCALE;
  s_tr.px[0]   = (int32_t)((ex + gx) * 16);
  s_tr.px[1]   = (int32_t)((mirror + gx) * 16);
  s_tr.py      = (int32_t)((ey + gy) * 16);
  s_tr.eye_hue = (uint8_t)(int)((cycle(t, 2000) + hue) * 256);

  for (int sx = 0; sx < FX_SIZE; sx++) {
    if (s_tr.top[sx] == 255) continue;
    const float top = s_tr.top[sx] - 2, bottom = s_tr.bottom[sx] + 1;
    s_tr.lid[sx] = (int16_t)((bottom + (top - bottom) * f.open / 256.0f) * 16);
  }
}

static inline uint16_t trippy_px(const Px& p) {
  const int32_t sn = s_tr.sn[p.r >> 2], cs = s_tr.cs[p.r >> 2];
  const int     down = (p.sx + p.sy) >> 1, up = (p.sx + FX_SIZE - 1 - p.sy) >> 1;
  // Position on the logo, 1/16 pixels from the top left.
  const int32_t x = FX_SIZE * 8 + ((p.x * cs + p.y * sn) >> 11) + s_tr.bend_x[0][p.sy] + s_tr.bend_x[1][down];
  const int32_t y = FX_SIZE * 8 - ((p.y * cs - p.x * sn) >> 11) + s_tr.bend_y[0][p.sx] + s_tr.bend_y[1][up];
  const int     sx = clampi(x >> 4, 0, FX_SIZE - 1), sy = clampi(y >> 4, 0, FX_SIZE - 1);
  uint32_t      m = s_mem.sticker[sy][sx];
  const int32_t shift = s_tr.hue_x[p.sx] + s_tr.hue_y[p.sy];
  const int32_t over  = abs(x - 8 - sx * 16) + abs(y - 8 - sy * 16);
  if (over > 32) {  // outside the table, where only background is: go on counting
    m += over >> 5;
    if (m > 31) m = 31;
  }
  if (m >> 5 == LOGO_EYE) {
    const int32_t below = y - s_tr.lid[sx];
    if (below >= 0) {
      if (below < 24) return s_neon_color[4][(s_tr.neon[NEON_FACE_LINE * 32].hue + shift) & 255];  // edge of the lid
      const int32_t dx = (x - s_tr.px[sx >= HALF]) >> 1, dy = (s_tr.py - y) >> 1;
      int32_t r, a;
      to_polar(dx, dy, &r, &a);  // r: 1024 = 240 * 1/8 pixels
      const int32_t q = (r * 15 * s_tr.pupil[a >> 4]) >> 13;  // 256 = edge of the pupil
      if (q < 256) return 0;
      // Rings in the shape of the pupil that run outward.
      return s_neon_color[q < 330 ? 5 : 0][((q >> 1) - s_tr.eye_hue) & 255];
    }
    m = LOGO_FUR * 32 + 6;  // closed
  }
  const Neon& n = s_tr.neon[m];
  return dim(s_neon_color[n.tint][(n.hue + shift) & 255], n.light);
}

// --- Kitties ---------------------------------------------------------------
// A swarm of small neon cats, faces cut out like in a pumpkin, that streams out of a slit pupil and grows on the way, ring
// after ring, without end. The rings have the pointed shape of the pupil and get rounder on
// the way (Karman-Trefftz transform: a conformal map, so the cats only change their size,
// not their shape). That map, bent
// by a few waves, is computed for a coarse grid once per frame; the pixels in between are
// interpolated. A finger turns the swarm around the pupil.

static constexpr int   KIT_RINGS = 10;     // more than ever fit on the glass
static constexpr float KIT_EDGE  = 0.12f;  // KitNode.u / 65536 at the edge of the pupil

enum KitMaterial { KIT_OUT, KIT_FUR, KIT_EAR, KIT_EYE, KIT_GRIN };
enum KitFace { KIT_OPEN, KIT_HAPPY, KIT_WINK, KIT_HEARTS, KIT_CROSSED };

static struct {
  bool     ready;
  uint16_t slide[KIT_N];          // each ring turns on its own
  uint16_t flow;
  int32_t  pupil;                 // its edge, in the units of KitNode.u
  float    rot, speed;  // by touch, clockwise turns (per second)
  bool     blinks, covers;          // covers: the lid is visible
  uint32_t blink_t;                 // start of the latest blink
  int16_t  lid[FX_SIZE];            // edge of the upper lid, as Px::y
  uint32_t rot_t;
} s_ki;

static float kit_distance(int step) { return step * 0.012f + step * step * 0.0004f; }

// Distance to the outline of the head, < 0 inside. The tile goes from -1 to 1, x >= 0.
static float kit_head(float x, float y) {
  static const float at[][2] = {{0, 0.36f},      {0.20f, 0.38f},  {0.62f, 0.86f},  {0.74f, 0.30f},
                                {0.80f, -0.06f}, {0.90f, -0.22f}, {0.76f, -0.32f}, {0.74f, -0.50f},
                                {0.52f, -0.68f}, {0.24f, -0.82f}, {0, -0.86f}};
  const int n    = sizeof(at) / sizeof(at[0]);
  float     best = 9;
  bool      in   = false;
  for (int i = 0; i + 1 < n; i++) {
    const float ax = at[i][0], ay = at[i][1], bx = at[i + 1][0] - ax, by = at[i + 1][1] - ay;
    const float l  = clamp01(((x - ax) * bx + (y - ay) * by) / (bx * bx + by * by));
    const float dx = x - ax - bx * l, dy = y - ay - by * l;
    best = min(best, dx * dx + dy * dy);
    if ((ay > y) != (ay + by > y) && x < ax + bx * (y - ay) / by) in = !in;
  }
  return in ? -sqrtf(best) : sqrtf(best);
}

static uint8_t kit_texel(int look, float x, float y) {
  const bool  right = x > 0;
  float       d     = kit_head(fabsf(x), y);
  int         m     = d > 0 ? KIT_OUT : KIT_FUR;
  x = fabsf(x);
  if (d < 0) {
    // Features: distance to their edge, > 0 inside.
    const float ear = min(min((x - 0.36f) * 0.75f - (y - 0.42f) * 0.66f, (y - 0.36f) * 0.8f), 0.62f - x);
    const float ex = x - 0.37f, ey = y + 0.08f;
    const bool  shut = look == KIT_HAPPY || (look == KIT_WINK && right);
    float       eye;
    if (shut) eye = 0.07f - fabsf(ey + 2.6f * ex * ex - 0.08f) - max(0.0f, fabsf(ex) - 0.20f);
    else if (look == KIT_HEARTS) eye = -0.30f * symbol_distance(0, fabsf(ex) / 0.27f, ey / 0.27f);
    else if (look == KIT_CROSSED) eye = -0.30f * symbol_distance(1, fabsf(ex) / 0.25f, ey / 0.25f);
    else {  // almond, the outer corner higher, with a slit pupil
      const float s = ey - 0.35f * ex;
      eye = min(0.9f * (0.21f - fabsf(s) - 2.6f * ex * ex), fabsf(ex) * 1.2f + fabsf(s) * 0.22f - 0.055f);
    }
    const float grin = min(-0.42f + 0.72f * x * x - y, y + 0.67f - 1.22f * x * x) * 0.85f;
    // A bit smaller than drawn, so that the color wins.
    d = max(max(ear - 0.03f, eye - 0.015f), grin - 0.01f);
    if (d > 0) m = eye > 0.015f ? KIT_EYE : grin > 0.01f ? KIT_GRIN : KIT_EAR;
    else d = -d;  // fur: how far the next feature is
  }
  int step = 0;
  while (step < 31 && kit_distance(step + 1) <= d) step++;
  return (uint8_t)(m * 32 + step);
}

// Pixels per cat, for the middle of a size step.
static float kit_pixels(int size) { return 2.5f * size + 1.25f; }

static void kitties_prepare(void) {
  s_ki.ready = true;
  neon_colors();
  for (int look = 0; look < KIT_FACES; look++) {
    for (int v = 0; v < KIT_TILE; v++) {
      for (int u = 0; u < KIT_TILE; u++) {
        s_mem.kit.tile[look][v][u] =
            kit_texel(look, (2 * u + 1) / (float)KIT_TILE - 1, (2 * v + 1) / (float)KIT_TILE - 1);
      }
    }
  }
  for (int size = 0; size < KIT_SIZES; size++) {
    const float px   = kit_pixels(size);
    const float in   = smooth(4, 10, px);         // too small for details
    const float seen = smooth(2, 6, px);          // smaller ones melt into a glow: sharp tips
    for (int i = 0; i < 256; i++) {
      const float cell = kit_distance(i & 31), d = cell * px / 2;
      float h = 0, tint = 0, light = 0;
      switch (i >> 5) {
        case KIT_OUT: {
          const float glow = smooth(0.26f, 0, cell);
          light = 0.4f + (0.75f * glow * glow - 0.4f) * seen;
          break;
        }
        case KIT_FUR:  light = 0.4f + (0.2f + 0.4f * smooth(0, 0.5f, d)) * seen; break;  // softer edge
        case KIT_EAR:  light = 0.4f * (1 - seen); break;
        // Usually black, see Kitty::face.
        case KIT_EYE:  h = 0.42f; tint = 1; light = (0.8f + 0.2f * smooth(0, 0.7f, d)) * in; break;
        case KIT_GRIN: h = 0.10f; tint = 6; light = (0.55f + 0.45f * smooth(0, 0.8f, d)) * in; break;
      }
      s_mem.kit.neon[size][i] = {(uint8_t)(int)(h * 256), (uint8_t)clampi((int)(tint + 0.5f), 0, 7),
                            (uint8_t)clampi((int)(light * 32 + 0.5f), 0, 32)};
    }
  }
}

// Blinks at the same time as the other eyes, but slower: a quarter of a second.
// Returns how far the lid is open, 0 .. 1.
static float kitties_blink(const FxFrame& f) {
  static constexpr int32_t kClose = 80, kShut = 40, kOpen = 130;  // ms
  const bool blinks = f.open < 256;
  int32_t    age    = (int32_t)(f.t - s_ki.blink_t);
  if (blinks && !s_ki.blinks && (age < 0 || age > kClose + kShut + kOpen)) {
    s_ki.blink_t = f.t - 30;  // it has already begun
    age          = 30;
  }
  s_ki.blinks = blinks;
  const float open = age < 0 ? 1 : max(1 - smooth(0, kClose, age), smooth(kClose + kShut, kClose + kShut + kOpen, age));
  s_ki.covers = open < 1;
  if (!s_ki.covers) return 1;
  for (int sx = 0; sx < FX_SIZE; sx++) {
    // Only the upper lid moves, from the upper rim of the glass to the lower one: it bends
    // like the rim it is near. The outer corner is a bit higher.
    const float x = 2 * sx - (FX_SIZE - 1), rim = sqrtf(250.0f * 250 - x * x);
    s_ki.lid[sx] = (int16_t)(rim * (2 * open - 1) + 0.3f * x * s_side * open * (1 - open));
  }
  return open;
}

static void kitties_begin(const FxFrame& f) {
  if (!s_ki.ready) {
    kitties_prepare();
    s_ki.blink_t = f.t - 100000;
  }
  const uint32_t t    = f.t;
  const float    open = kitties_blink(f);

  // Turned by touch: it rolls on, swings back and forth, and finds back so slowly (40 s per
  // turn) that nobody notices. While it turns, the middle lags behind a little.
  const float   rot = spin_angle(t, [](uint32_t) { return 0.0f; }, true, 40, nullptr, true);
  const int32_t ms  = (int32_t)(t - s_ki.rot_t);
  if (ms < 0 || ms > 500) s_ki.speed = 0;
  else if (ms > 0) s_ki.speed += (wrap(rot - s_ki.rot) * 1000 / ms - s_ki.speed) * (1 - expf(-ms / 150.0f));
  s_ki.rot   = rot;
  s_ki.rot_t = t;
  const float drag   = 0.13f * soft_limit(s_ki.speed);
  const float energy = fabsf(soft_limit(s_ki.speed / 2));

  // Something bigger in the second half of every phrase, over on the 1, in turn: a swirl, or the
  // cats fade ring by ring until only their eyes and grins are left.
  const bool  fades = f.song / 16000 & 1;
  const float big   = planned(f.song, 16000, 8000, 8000);
  const float wind  = fades || big < 0 ? 0 : smooth(0, 0.5f, big) * (1 - smooth(0.5f, 1, big));

  // The pupil: two arcs that meet in pointed tips. Half its height and width, units of Px.
  const float tall = 140 + 10.0f * f.pupil / 1024;
  const float wide = 22 + 36.0f * f.pupil / 1024 + 2 * fsin(cycle(t, 3100));
  const float bend = 1 / (2 - 4 * atanf(wide / tall) / kPi);  // straightens the corner at the tips
  const float cx = -(f.gazeX - 512) * 26.0f / 512 - 6 * s_side, cy = (f.gazeY - 512) * 24.0f / 512;
  s_ki.pupil = (int32_t)(KIT_EDGE * 65536);

  // Outward one ring per beat.
  s_ki.flow = (uint16_t)(int32_t)(cycle(t, 500 * KIT_N) * 65536 + 0.5f * energy * 65536 / KIT_N);

  const float melt = 3 + 5 * wander(t, 4900, 401) + 5 * energy;
  const float w0 = cycle(t, 5300), w1 = cycle(t, 6700), w2 = cycle(t, 4100), w3 = cycle(t, 7900);
  const float swirl = 0.10f * fsin(cycle(t, 12700)) + 0.85f * wind + 0.8f * drop_swell(f, 2.5f);
  for (int i = 0; i < KIT_NODES; i++) {
    for (int j = 0; j < KIT_NODES; j++) {
      const float x0 = i * 2.0f * KIT_GRID - FX_SIZE, y0 = FX_SIZE - j * 2.0f * KIT_GRID;
      // Calm near the pupil: that one keeps its shape.
      const float soft = melt * clamp01((x0 * x0 + y0 * y0) / 30000.0f);
      const float mx = x0 * s_side;
      const float x = (x0 - cx) * s_side + soft * (fsin(y0 * 0.0040f + w0) + 0.6f * fsin((mx + y0) * 0.0052f - w1));
      const float y = y0 - cy + soft * (fsin(mx * 0.0043f - w2) + 0.6f * fsin((mx - y0) * 0.0048f + w3));
      // z = along + i across, tips at 1 and -1. s = ((z - 1) / (z + 1)) ^ bend, w = (1 + s) / (1 - s):
      // the pupil becomes the circle |w| = 1.
      const float along = y / tall, across = x / tall, rr = along * along + across * across;
      const float d1 = max((along - 1) * (along - 1) + across * across, 1e-4f);  // squared
      const float d2 = max((along + 1) * (along + 1) + across * across, 1e-4f);
      const float ps = atan2f(2 * across, rr - 1) * bend / (2 * kPi);
      const float s  = expf(0.5f * bend * logf(d1 / d2));
      const float re = 2 * s * fsin(ps + 0.25f), im = 2 * s * fsin(ps), ss = 1 + s * s;
      const float e1 = ss + re, e2 = max(ss - re, 1e-6f);  // |1 + s|, |1 - s| squared
      const float u  = logf(e1 / e2) / (4 * kPi) + KIT_EDGE;
      const float v  = atan2f(im, 1 - s * s) / (2 * kPi);
      KitNode& n = s_mem.kit.node[i][j];
      n.u    = (uint16_t)(u * 65536);
      n.v    = (uint16_t)(int32_t)((v + swirl * u - (rot - drag * (1 - (u - KIT_EDGE) / 0.22f)) * s_side) * 65536);
      n.size = (uint16_t)min(tall * sqrtf(d1 * d2 * e1 * e2) / (4 * s * bend) * (kPi / KIT_N) * 256, 65535.0f);
    }
  }

  const int   first = (uint16_t)(s_ki.pupil - s_ki.flow) * KIT_N >> 16;
  const float into  = ((uint16_t)(s_ki.pupil - s_ki.flow) * KIT_N & 0xFFFF) / 65536.0f;
  const float hue   = cycle(t, 15000) + 0.15f * energy;
  const float dance = fsin(cycle(t, 2000));  // leans over to beats 2 and 4
  for (int k = 0; k < KIT_RINGS; k++) {
    const int   ring = (first + k) % KIT_N;
    const float out  = k - into;  // rings away from the pupil
    // Neighbors turn against each other, half a cat apart at first.
    const int32_t way = turn(t, 90000) * 16;
    s_ki.slide[ring]  = (uint16_t)(ring & 1 ? way + 32768 / KIT_N : -way);

    float body = 1;
    if (fades && big >= 0) {  // runs outward, and later the bodies come back the same way
      const float at = big * 1.5f - out * 0.06f;
      body = 1 - smooth(0.05f, 0.30f, at) * (1 - smooth(0.75f, 1.05f, at));
    }
    for (int i = 0; i < KIT_N; i++) {
      const uint32_t id = (uint32_t)(ring * KIT_N + i);
      Kitty& c = s_mem.kit.cat[ring][i];
      // Two rainbow arms; every cat a bit off.
      const float h = hue + (3.0f * ring + 2.0f * i) / KIT_N + 0.08f * rnd(id);
      c.hue  = (uint8_t)(int)((h - floorf(h)) * 256);
      const float shine = 0.95f + 0.05f * fsin(cycle(t, 3300) - out * 0.22f + 2.0f * i / KIT_N);
      c.face = (uint8_t)clampi((int)(32 * (1 - body) + 0.5f), 0, 32);  // lights up without the body
      c.body = (uint8_t)clampi((int)(32 * shine * body), 0, 32);
      c.tilt = (int8_t)(dance * ((ring + i) & 1 ? 15 : -15));
      const uint32_t kind = hash32(id + 5000) % 12;
      c.look = kind == 0 ? KIT_HEARTS : kind == 1 ? KIT_CROSSED : KIT_OPEN;
      // Now and then one winks or smiles; when the big eye blinks, all close their eyes.
      const uint32_t slot = t / 1000 + id * 7;
      if (rnd(slot * 193 + id) < 0.16f) c.look = hash32(slot + id) & 1 ? KIT_WINK : KIT_HAPPY;
      if (open < 0.7f) c.look = KIT_HAPPY;
    }
  }
}

static inline uint16_t kitties_at(uint32_t u, uint32_t v, uint32_t size) {
  // Only from here on the cats are computed.
  if ((int32_t)u < s_ki.pupil) return 0;
  // Distance to the pupil, 1/16 pixels.
  const int32_t edge = ((int32_t)u - s_ki.pupil) * (int32_t)(size >> 4) / (65536 / KIT_N);
  int32_t light = edge < 48 ? edge * 32 / 48 : 32;  // they appear out of the dark
  const uint32_t ring = (uint32_t)(uint16_t)(u - s_ki.flow) * KIT_N;
  const uint32_t at   = (uint32_t)(uint16_t)(v + s_ki.slide[ring >> 16]) * KIT_N;
  const Kitty&   c    = s_mem.kit.cat[ring >> 16][at >> 16];
  const int32_t  tv   = (ring & 0xFFFF) * KIT_TILE >> 16;
  const int32_t  tu   = clampi((int32_t)((at & 0xFFFF) * KIT_TILE >> 16) + ((tv - KIT_TILE / 2) * c.tilt >> 6),
                               0, KIT_TILE - 1);
  const uint32_t m    = s_mem.kit.tile[c.look][tv][tu];
  const uint32_t s    = size / 640;  // kit_pixels()
  const Neon&    n    = s_mem.kit.neon[s < KIT_SIZES ? s : KIT_SIZES - 1][m];
  light = light * n.light * (m >> 5 >= KIT_EYE ? c.face : c.body) >> 10;
  return dim(s_neon_color[n.tint][(n.hue + c.hue) & 255], light);
}

// A column or a row: step is the way to the next node along it, side to the next line.
static void kitties_line(const KitNode* node, int side, int step, int part, int from, int to, uint16_t* out) {
  const int32_t q = 2 * part + 1;  // 1/16 of the way
  for (int i = from; i < to;) {
    const int      k = i / KIT_GRID, end = min(to, (k + 1) * KIT_GRID);
    const KitNode *a = node + k * step, *b = a + step;
    // * 16. v wraps around: differences are signed.
    const int32_t u0 = a->u * 16 + (a[side].u - a->u) * q, u1 = b->u * 16 + (b[side].u - b->u) * q;
    const int32_t s0 = a->size * 16 + (a[side].size - a->size) * q, s1 = b->size * 16 + (b[side].size - b->size) * q;
    const int32_t v0 = a->v * 16 + (int16_t)(a[side].v - a->v) * q;
    const int32_t v1 = v0 + (int16_t)(b->v - a->v) * 16 +
                       ((int16_t)(b[side].v - b->v) - (int16_t)(a[side].v - a->v)) * q;
    int32_t w = 2 * (i - k * KIT_GRID) + 1;
    for (; i < end; i++, w += 2) {
      out[i] = kitties_at((uint32_t)(u0 * 16 + (u1 - u0) * w) >> 8, (uint32_t)(v0 * 16 + (v1 - v0) * w) >> 8,
                          (uint32_t)(s0 * 16 + (s1 - s0) * w) >> 8);
    }
  }
}

// A black lid, with one half lit pixel as a softer edge.
static inline uint16_t kitties_lid(int sx, int sy, uint16_t eye) {
  const int32_t in = s_ki.lid[sx] - ((FX_SIZE - 1) - 2 * sy);  // half pixels, < 0 on the lid
  return in <= 0 ? 0 : in <= 2 ? dim(eye, 16) : eye;
}

static void kitties_column(int sx, int from, int to, uint16_t* out) {
  kitties_line(&s_mem.kit.node[sx / KIT_GRID][0], KIT_NODES, 1, sx % KIT_GRID, from, to, out);
  if (!s_ki.covers) return;
  for (int sy = from; sy < to; sy++) out[sy] = kitties_lid(sx, sy, out[sy]);
}
static void kitties_row(int sy, int from, int to, uint16_t* out) {
  kitties_line(&s_mem.kit.node[0][sy / KIT_GRID], 1, KIT_NODES, sy % KIT_GRID, from, to, out);
  if (!s_ki.covers) return;
  for (int sx = from; sx < to; sx++) out[sx] = kitties_lid(sx, sy, out[sx]);
}

// --- Disco grin ------------------------------------------------------------
// The cat of the sticker with a mirror ball in its mouth: only a part of it shows between
// the lips, like teeth. It tears the mouth open, further with every jerk, until forehead
// and chin are pushed out of the glass and only the ball is left. Later the mouth snaps
// shut again and the cat winks.
//
// The picture is bent column by column. Two curves along the lips cut the logo in three:
// what is above and below moves away, and the ball appears between them.

static constexpr int   kMawMs   = 16000;  // one round: a phrase
static constexpr float kMawHalf = 95;     // half width of the mouth on the logo, pixels
static MawTables& s_mw = s_own.disco.maw;

// How far the mouth is open at time t of a round: 0 = grin, 1 = only the ball. It pulls on the 1 and
// 3 of bar 3 and on the 1 of bar 4. The ball is free from bar 5 on, and for the next phrase the
// mouth is shut.
static float maw_open(int32_t t) {
  static const struct { uint16_t ms; float open; } keys[] = {
      {0, 0},        {4000, 0},     {4350, 0.17f}, {5000, 0.11f}, {5350, 0.36f}, {6000, 0.29f},
      {6350, 0.57f}, {7200, 0.49f}, {8000, 1},     {13500, 1},    {15000, -0.05f}, {15300, 0.03f},
      {15600, 0},    {kMawMs, 0}};
  t = (t + kMawMs) % kMawMs;
  int i = 1;
  while (t >= keys[i].ms) i++;
  return keys[i - 1].open + (keys[i].open - keys[i - 1].open) * smooth(keys[i - 1].ms, keys[i].ms, t);
}

// How hard it pulls at the moment, 0 .. 1.
static float maw_jerk(int32_t t) { return clamp01((maw_open(t + 60) - maw_open(t - 60)) * 9); }

// Turns of the head, > 0: clockwise. Rocks to the music and trembles while it pulls.
static float maw_own(uint32_t t) {
  const int32_t in = s_mw.in;
  return s_side * (0.016f * fsin(cycle(t, 2000)) * (1 - smooth(0.6f, 1, maw_open(in))) +
                   0.005f * maw_jerk(in) * fsin(cycle(t, 90)));
}

// Finds the curves along the lips in the picture of the logo.
static void maw_prepare(void) {
  // The lowest white area of every column, without the curls at the corners. There are
  // also thin white leftovers along the outline of the head.
  for (int dir : {-1, 1}) {
    float top = 0, bottom = 0;
    for (int i = 0; i < HALF; i++) {
      const int at = max(i, 17);  // the nose touches the mouth in the middle
      const int sx = dir < 0 ? HALF - 1 - at : HALF + at;
      int lo, up = FX_SIZE;
      do {
        lo = up - 1;
        while (lo > HALF && s_mem.sticker[lo][sx] >> 5 != LOGO_GRIN) lo--;
        up = lo;
        while (up > HALF && s_mem.sticker[up - 1][sx] >> 5 == LOGO_GRIN) up--;
      } while (up > HALF && lo - up < 8);
      if (i == 0) {
        top    = up + 3;
        bottom = lo - 3;
      } else if (i < kMawHalf && lo - up >= 8) {
        top    = max(top - 1.2f, min(top + 1.2f, up + 3.0f));  // steps over the curls
        bottom = max(bottom - 2.5f, min(bottom + 2.5f, lo - 3.0f));
      }
      // They meet in the corners of the mouth.
      const float gap = max(0.0f, min(bottom - top, (kMawHalf - i) * 2)) / 2, center = (top + bottom) / 2;
      const int   col = dir < 0 ? HALF - 1 - i : HALF + i;
      s_mw.upper[col] = center - gap;
      s_mw.lower[col] = center + gap;
    }
  }
  for (int i = 0; i < 128; i++) {
    const uint32_t h   = hash32(i + 700);
    const int      big = i >> 6;
    // Far enough from the edge of the field for the points of the star.
    s_mw.spark[big][i >> 3 & 7][i & 7].x = (uint8_t)(big ? 22 + h % 21 : 12 + h % 9);
    s_mw.spark[big][i >> 3 & 7][i & 7].y = (uint8_t)(big ? 22 + (h >> 8) % 21 : 12 + (h >> 8) % 9);
  }
}

static void maw_begin(const FxFrame& f) {
  if (!s_st.ready) {
    sticker_prepare();
    maw_prepare();
  }
  const int32_t in    = s_mw.in = f.song % kMawMs;
  // At a drop the cat tears its mouth open at once, however far it was, and the ball goes off in it.
  const float   torn  = f.drop_s < 4.6f ? f.force * smooth(0, 0.16f, f.drop_s) * (1 - smooth(3.4f, 4.6f, f.drop_s)) : 0;
  const float   own   = maw_open(in), open = own + (1 - own) * torn, wide = clamp01(open);
  const float   jerk  = max(maw_jerk(in), f.drop_s < 0.3f ? f.force * (1 - f.drop_s / 0.3f) : 0);
  const float   ball  = smooth(0.6f, 1, open);

  // At a drop all of it gets a hard push, too, as if somebody had scratched it. A small one only
  // jerks it to the side: with the mouth half open, the cat spinning around would flicker.
  const float push  = f.force < 1 ? 0.2f * drop_swell(f, 1.6f) : drop_turn(f, 3, 4);
  const float angle = (-spin_angle(f.t, maw_own, true, 2) - s_side * push) * 2 * kPi;
  s_mw.sn = (int32_t)lroundf(sinf(angle) * 16384);
  s_mw.cs = (int32_t)lroundf(cosf(angle) * 16384);

  // The ball sways behind the grin and turns once while it is free.
  const float spin = smooth(4000, 15500, in) + 0.02f * fsin(cycle(f.t, 6000)) + (f.force < 1 ? 0 : drop_turn(f, 1, 16));
  // It stays bright while it whirls, or its spots of light going around would flicker.
  const float whirl = f.drop_s < 2.5f ? f.force * smooth(0, 0.05f, f.drop_s) * (1 - smooth(0.8f, 2.5f, f.drop_s)) : 0;
  const float flood = max(1.3f * f.hit, 0.8f * whirl);
  disco_light(f.t, f.song, (int32_t)(spin * 4096) * -s_side, 0.05f + 0.55f * (1 - ball), 0, flood);

  const float half = kMawHalf + 37 * open;  // the mouth gets wider than the glass
  const float zoom = half / kMawHalf, axis = LOGO_MIRROR / 2;
  s_mw.shrink = (int32_t)(1024 / zoom);
  s_mw.lips   = open < 0.95f ? 1 : 0;
  for (int sx = 0; sx < FX_SIZE; sx++) {
    const float n = (sx + 0.5f - axis) / half, u = axis + n * kMawHalf;
    const float at = max(0.0f, min(FX_SIZE - 1.001f, u - 0.5f));
    const int   i  = (int)at;
    const float a  = s_mw.upper[i] + (s_mw.upper[i + 1] - s_mw.upper[i]) * (at - i);
    const float b  = s_mw.lower[i] + (s_mw.lower[i + 1] - s_mw.lower[i]) * (at - i);
    const float round = half * sqrtf(max(0.0f, 1 - n * n));
    const float up = a + (HALF - round - a) * open, lo = b + (HALF + round - b) * open;
    s_mw.u[sx]       = (int16_t)(u * 16);
    s_mw.up[sx]      = (int16_t)(up * 16);
    s_mw.lo[sx]      = (int16_t)(max(up, lo) * 16);
    s_mw.mid[sx]     = (int16_t)((up + lo) * 8);
    s_mw.from_up[sx] = (int16_t)(a * 16);
    s_mw.from_lo[sx] = (int16_t)(b * 16);
  }

  // Squeezes its eyes at every jerk; winks on beat 3 when all is over, one eye on each display.
  const float squint = 1 - 0.6f * jerk;
  const float wink   = 1 - smooth(950, 1100, in) * (1 - smooth(1600, 1800, in));
  sticker_eyes(f, squint * (s_side < 0 ? wink : 1), squint * (s_side < 0 ? 1 : wink),
               0.75f + 0.55f * f.pupil / 1024 + 0.6f * wide);

  // The stars twinkle, each in its own time, and drift past slowly. They are dim, so that
  // they stay behind the cat.
  const float hue = cycle(f.t, 17000);
  for (int i = 0; i < 128; i++) {
    const int   big  = i >> 6, row = i >> 3 & 7;
    const float glow = 0.5f + 0.5f * fsin(cycle(f.t, 1700 + (uint32_t)(rnd(i + 500) * 2300)) + rnd(i + 600));
    const float size = big ? 9 + 6 * rnd(i + 800) : 4 + 5 * rnd(i + 800);  // pixels
    s_mw.drift[big][row] = (uint8_t)(int)((cycle(f.t, row & 1 ? 31000 : 43000) * s_side + rnd(big * 8 + row + 40)) * 256);
    s_mw.spark[big][row][i & 7].size  = (uint8_t)(16 * sqrtf(size * (0.1f + 0.9f * glow)));
    s_mw.spark[big][row][i & 7].color = rgb(hsv(hue + rnd(i + 300), 0.80f, 0.70f));
  }

  // Glints on the free ball.
  for (int i = 0; i < kMawStars; i++) {
    const uint32_t slot  = 1300 + 370 * i;
    const float    flare = event(f.t, slot, 650, 90 + i);
    const uint32_t h     = hash32(f.t / slot * 8 + i + 1000);
    const float    a = (h & 1023) / 1024.0f, r = 25 + ((h >> 10) & 63);
    s_mw.star_x[i] = (int32_t)(HALF + r * fcos(a));
    s_mw.star_y[i] = (int32_t)(HALF + r * fsin(a));
    s_mw.star[i]   = flare < 0 ? 0 : (int32_t)(16 * sqrtf(30 * ball * fsin(flare / 2)));
  }
}

static inline uint16_t maw_sparks(const Px& p) {
  for (int big = 1; big >= 0; big--) {
    const int   shift = 5 + big, mask = (1 << shift) - 1;
    const int   row = p.sy >> shift, u = (p.sx + s_mw.drift[big][row]) & 255;
    const auto& s   = s_mw.spark[big][row][u >> shift];
    const int32_t in = s.size - s_st.root[abs((u & mask) - s.x)] - s_st.root[abs((p.sy & mask) - s.y)];  // four points
    if (in <= 0) continue;
    return dim(s.color, min((int32_t)32, 9 + in * 3 / 2));
  }
  return 0;
}

static inline uint16_t maw_px(const Px& p) {
  // Position in the upright picture, 1/16 pixels from the top left.
  const int32_t x  = FX_SIZE * 8 + ((p.x * s_mw.cs + p.y * s_mw.sn) >> 11);
  const int32_t y  = FX_SIZE * 8 - ((p.y * s_mw.cs - p.x * s_mw.sn) >> 11);
  const int     sx = clampi(x >> 4, 0, FX_SIZE - 1);
  const int32_t above = s_mw.up[sx] - y, below = y - s_mw.lo[sx];
  uint32_t      black = 0;
  if (above > 0 || below > 0) {
    const int32_t u = s_mw.u[sx] + (((x & 15) * s_mw.shrink) >> 10) - 8;
    const int32_t v = above > 0 ? s_mw.from_up[sx] - (above * s_mw.shrink >> 10)
                                : s_mw.from_lo[sx] + (below * s_mw.shrink >> 10);
    const int col = u >> 4, row = v >> 4;
    // The logo ends before the display does.
    const uint32_t t = (unsigned)col < FX_SIZE && (unsigned)row < FX_SIZE ? s_mem.sticker[row][col]
                                                                          : LOGO_FOIL * 32;
    black = t & 31;
    uint16_t c;
    switch (t >> 5) {
      case LOGO_FUR: c = kLogoFur; break;
      case LOGO_EAR: c = kLogoEar; break;
      case LOGO_EYE: return dim(sticker_eye(u, v, col), 32 - black);
      case LOGO_FOIL: return dim(maw_sparks(p), 32 - black);
      default: goto ball;
    }
    return dim(c, 32 - black);
  }
ball:
  // Its rows follow the grin.
  uint16_t c = disco_tile((x >> 3) - (FX_SIZE - 1), clampi(HALF + ((y - s_mw.mid[sx]) >> 4), 0, FX_SIZE - 1));
  if (s_mw.lips) {
    const int32_t depth = min(-above, -below);
    if (depth < 96) black = max(black, (uint32_t)(depth < 0 ? 16 : 16 - depth / 6));
  }
  return black ? dim(c, 32 - black) : c;
}

// Puts the glints over a finished line. across: their distance from the line is measured
// in this coordinate, along: their position on it.
static void maw_stars(const int32_t* across, const int32_t* along, int index, int from, int to, uint16_t* out) {
  for (int i = 0; i < kMawStars; i++) {
    const int32_t d = abs(index - across[i]);
    if (d >= 32 || s_mw.star[i] <= s_st.root[d]) continue;
    for (int k = max(from, (int)along[i] - 31); k < min(to, (int)along[i] + 32); k++) {
      const int32_t in = s_mw.star[i] - s_st.root[d] - s_st.root[abs(k - along[i])];  // four long points
      if (in > 0) out[k] = mix(out[k], 0xFFFF, in * 3 > 32 ? 32 : in * 3);
    }
  }
}

template <uint16_t (*pixel)(const Px&)>
static void render_row(int sy, int from, int to, uint16_t* out);

static void maw_column(int sx, int from, int to, uint16_t* out) {
  render_column<maw_px>(sx, from, to, out);
  maw_stars(s_mw.star_x, s_mw.star_y, sx, from, to, out);
}
static void maw_row(int sy, int from, int to, uint16_t* out) {
  render_row<maw_px>(sy, from, to, out);
  maw_stars(s_mw.star_y, s_mw.star_x, sy, from, to, out);
}

// --- Cat tunnel ------------------------------------------------------------
// The camera dives into an eye of the cat. In the pupil sits the next cat in another
// color, and so on without an end. The left display dives into the left eye, the right one
// into the right eye. It can be turned by touch, then the displays mirror each other.
//
// All cats are the logo at scales that differ by kDiveStep, around one fixed point: once
// the next cat is as large as the first one was, it takes its place and nothing jumps.

static constexpr uint32_t kDiveMs   = 8000;  // from one cat to the next: four bars
static constexpr float    kDiveStep = 13;    // size of a cat / size of the one in its pupil
// Largest circle that fits into the left eye, in pixels of the logo. The pupil fills it, and at kDiveStep it covers the display: kDiveR * kDiveStep > HALF.
static constexpr float kDiveX = 71.0f, kDiveY = 112.5f, kDiveR = 9.8f;

// Squared radius of the pupil without the shadow at its edge, 1/256 square pixels.
static constexpr int32_t kDiveClear = (int32_t)(kDiveR * kDiveR * 256 * 0.87f);

// The glint next to it, 1/64 pixels from the pupil; squared radius, 1/256 square pixels.
static constexpr int32_t kDiveGlintX = (int32_t)(13.9f * 64), kDiveGlintY = 2 * 64;
static constexpr int32_t kDiveGlint = (int32_t)(2.6f * 2.6f * 256);

struct DiveCat {
  bool     on;
  int32_t  mc, ms, x0, y0;  // display -> logo, 1/65536 pixels
  const uint8_t* map;       // logo at full, half or quarter size, ...
  uint8_t  shift;           // ... as a power of two
  int32_t  sharp;           // of the outlines, 256 = as in the logo
  uint16_t fur, ear;
  int32_t  open[2];         // lids of both eyes, 256 = open
  bool     close;           // too close to see it blink
  const uint8_t* iris;      // nullptr = black
  int32_t  iris_rows;
  int32_t  cx, cy, zoom;    // near pupil on the display, as Px; from there to to_polar(), * 16
  uint8_t  fine;            // size of the iris picture: 0 = as in flash, 1 = half, ...
  int32_t  ring[2];         // Px::r -> its rows * 65536, for the near and the other eye
  int32_t  glow;            // light of the rings around the cat, 0 .. 32
  int32_t  hue;
};
static struct {
  DiveCat cat[3];     // the first one is the largest
  int32_t eye_x[2];   // pupils, 1/256 pixels
  int32_t near;       // eye that the camera dives into
  int32_t next_x;     // from the cat in the near pupil to the one in the other pupil, 1/65536 pixels
  int32_t roll, ring;
  int32_t iris_rows;
  const uint8_t* iris[4];  // unrolled around the pupil; each half as large as the one before
  uint16_t shade[256];     // its brightness -> color
  uint8_t* small;     // the logo at half and quarter size, in PSRAM
  // Hyperspeed: 0 .. 32, the colors behind the cats, and whether shade[] is that of a drop.
  int32_t  rush;
  uint16_t back[2];
  bool     tinted;
} s_dv;

// Is there an area of material m at this pixel or up to `reach` pixels away? That is where
// 3 x 3 pixels are of that kind and not black.
static bool dive_area(int x, int y, int m, int reach) {
  for (int cy = max(1, y - reach); cy <= min(FX_SIZE - 2, y + reach); cy++) {
    for (int cx = max(1, x - reach); cx <= min(FX_SIZE - 2, x + reach); cx++) {
      int same = 0;
      while (same < 9) {
        const uint8_t q = logo_sticker[FX_SIZE - 1 - (cy + same / 3 - 1)][cx + same % 3 - 1];
        if (q >> 5 != m || (q & 31) >= 24) break;
        same++;
      }
      if (same == 9) return true;
    }
  }
  return false;
}

// The logo has thin seams of other materials along its lines. Close up they would be seen,
// so they are given to the nearest area.
static void dive_clean(void) {
  uint8_t (*const map)[FX_SIZE] = s_mem.sticker;
  for (int y = 0; y < FX_SIZE; y++) {
    for (int x = 0; x < FX_SIZE; x++) {
      const int m = map[y][x] >> 5;
      if (m == LOGO_EYE || m == LOGO_EAR || (m != LOGO_FUR && dive_area(x, y, m, 3))) continue;
      int to = -1;
      for (int reach = 0; to < 0 && reach < 5; reach++) {
        if (dive_area(x, y, LOGO_FUR, reach)) to = LOGO_FUR;
        else if (dive_area(x, y, LOGO_EYE, reach)) to = LOGO_EYE;
      }
      if (to < 0) to = LOGO_FUR;
      map[y][x] = (uint8_t)(to * 32 | (map[y][x] & 31));
    }
  }
  // Soften the outlines of the eyes and ears: sharpened again they are smooth curves, not
  // steps. Not at the mouth, its lines are too thin.
  uint8_t above[FX_SIZE], line[FX_SIZE];
  memcpy(above, map[0], FX_SIZE);
  for (int y = 1; y < FX_SIZE - 1; y++) {
    memcpy(line, map[y], FX_SIZE);
    const uint8_t* const rows[3] = {above, line, map[y + 1]};
    for (int x = 1; x < FX_SIZE - 1; x++) {
      int  sum = 8;
      bool white = false;
      for (int i = 0; i < 9; i++) {
        const uint8_t q = rows[i / 3][x + i % 3 - 1];
        sum += (q & 31) * (i % 2 ? 2 : i == 4 ? 4 : 1);
        white |= q >> 5 == LOGO_GRIN;
      }
      if (!white) map[y][x] = (uint8_t)((line[x] & 0xE0) | (sum >> 4));
    }
    memcpy(above, line, FX_SIZE);
  }
}

// The iris is the picture of a baked eye, in anthracite. From afar it is read from smaller
// copies, otherwise it would flicker.
static constexpr int   kIrisCols = 512;
static constexpr float kIrisReach = 33;  // from the middle to the last row, in pixels of the logo
static constexpr float kIrisLight = 0.32f;  // of its brightest spots, 0 = black .. 1

// The iris is gray; in hyperspeed (glow: 0 .. 1) it is neon, like everything that is dark otherwise.
static void dive_shade(float glow, float hot) {
  const Color bright = mix({0.65f, 0.42f, 1}, {0.3f, 1, 1}, hot);
  for (int i = 0; i < 256; i++) {
    const float v = 0.75f + 0.25f * i / 255;
    s_dv.shade[i] = rgb(mix(hsv(0.62f, 0.15f, kIrisLight * i / 255), {v * bright.r, v * bright.g, v * bright.b}, glow));
  }
}

static void dive_iris(void) {
  static bool done = false;
  if (done) return;
  done = true;
  const EyeRuntime* eye = nullptr;
  for (unsigned n = 0; n < EYE_GALLERY_NUM; n++) {
    if (!strcmp(eye_gallery[n].name, "amber_almond") && eye_gallery[n].iris_map_width == kIrisCols) eye = &eye_gallery[n];
  }
  if (!eye) return;  // black
  uint8_t* to = (uint8_t*)ps_malloc(kIrisCols * eye->iris_map_height * 4 / 3);
  if (!to) return;
  s_dv.iris_rows = eye->iris_map_height;
  s_dv.iris[0]   = to;
  for (int i = 0; i < kIrisCols * s_dv.iris_rows; i++) {
    const int32_t c = eye->iris[i];
    const int32_t v = clampi(((c >> 11) * 5 + ((c >> 5) & 63) * 3) * 255 / 254, 0, 255);  // brightness
    *to++ = (uint8_t)(v * v / 255);  // more contrast: the fibers have to show in the dark
  }
  for (int n = 1; n < 4; n++) {
    const int cols = kIrisCols >> n, rows = s_dv.iris_rows >> n;
    s_dv.iris[n] = to;
    for (int y = 0; y < rows; y++) {
      for (int x = 0; x < cols; x++) {
        const uint8_t* const q = s_dv.iris[n - 1] + (y * cols * 2 + x) * 2;
        *to++ = (uint8_t)((q[0] + q[1] + q[cols * 2] + q[cols * 2 + 1] + 2) >> 2);
      }
    }
  }
  dive_shade(0, 0);
}

// Shrinks a picture of the logo to half its size.
static void dive_shrink(const uint8_t* from, int size, uint8_t* to) {
  for (int y = 0; y < size; y += 2) {
    for (int x = 0; x < size; x += 2) {
      const uint8_t* q = from + y * size + x;
      const uint8_t  four[4] = {q[0], q[1], q[size], q[size + 1]};
      int dark = 2, best = 0;
      for (int i = 0; i < 4; i++) {
        dark += four[i] & 31;
        if ((four[i] & 31) < (four[best] & 31)) best = i;
      }
      *to++ = (uint8_t)((four[best] & 0xE0) | (dark >> 2));
    }
  }
}

// The dive goes straight ahead. Only a finger turns it, and then it finds back upright.
static float dive_own(uint32_t) { return 0; }

// The first color is the purple of the logo, the others follow around the color wheel.
static float dive_hue(uint32_t n) {
  static const float hues[] = {0.763f, 0.90f, 0.53f, 0.05f, 0.66f, 0.38f};
  return hues[n % 6];
}

static constexpr int   kRush  = 3;  // cats that fly past at a drop
static constexpr float kRushS = 3.2f;

static void dive_cat(DiveCat& c, float scale, float hue, float glow, float hot, float fx, float fy, float sn,
                     float cs) {
  c.on = scale > 0.03f;
  if (!c.on) return;
  const float unit = 65536 / scale;
  c.mc = (int32_t)lroundf(cs * unit / 2);
  c.ms = (int32_t)lroundf(sn * unit / 2);
  // Texel centers are at .5, the map is read with its texels at whole numbers.
  c.x0 = (int32_t)((HALF + fx) * 65536 - fx * unit);
  c.y0 = (int32_t)((HALF + fy) * 65536 - fy * unit);
  c.shift = scale > 0.45f || !s_dv.small ? 0 : scale > 0.2f ? 1 : 2;
  c.map   = c.shift == 0 ? s_mem.sticker[0] : c.shift == 1 ? s_dv.small : s_dv.small + HALF * HALF;
  c.sharp = (int32_t)(256 * max(1.5f, scale * 0.8f));

  c.hue  = (int32_t)(hue * 256);
  c.fur  = rgb(mix(mix(hsv(hue, 0.68f, 1), neon_wheel(hue - 0.58f), glow), {1, 1, 0}, hot));
  c.ear  = rgb(mix(mix(hsv(hue + 0.12f, 0.68f, 1), neon_wheel(hue - 0.38f), glow), {1, 1, 1}, hot));

  c.close = scale > 1.7f;
  c.zoom  = (int32_t)(16 * min(4.0f, max(0.625f, 3 / scale)));
  c.fine  = scale > 6 ? 0 : scale > 3 ? 1 : scale > 1.5f ? 2 : 3;
  c.iris      = s_dv.iris[c.fine];
  c.iris_rows = s_dv.iris_rows >> c.fine;
  const float row = c.iris_rows / kIrisReach * FX_SIZE / 1024 * 65536;
  c.ring[0] = (int32_t)(row * 8 / (c.zoom * scale));
  c.ring[1] = (int32_t)(row / 6);
  c.glow  = (int32_t)(32 * smooth(0.12f, 0.6f, scale));
}

static void dive_begin(const FxFrame& f) {
  if (!s_st.ready) {
    sticker_prepare();
    dive_clean();
    if (!s_dv.small) {
      s_dv.small = (uint8_t*)ps_malloc(HALF * HALF * 5 / 4);
      if (s_dv.small) {
        dive_shrink(s_mem.sticker[0], FX_SIZE, s_dv.small);
        dive_shrink(s_dv.small, HALF, s_dv.small + HALF * HALF);
      }
    }
  }
  dive_iris();
  // A drop is hyperspeed: through some more cats in a rush. Their hues slide over to those of the
  // cats that would be there without it, so that nothing jumps at the end.
  const uint32_t own  = f.song / kDiveMs;
  const int      cats = (int)drop_part(f, kRush);
  const float    rush = drop_turn(f, cats, kRushS), at = cycle(f.song, kDiveMs) + rush;
  const uint32_t n    = own + (uint32_t)at;
  const float    in   = at - (int)at;
  const float    slid = f.drop_s < kRushS ? smooth(0, 1, f.drop_s / kRushS) : 1;
  // Always equally fast: everything grows by the same factor in the same time.
  const float scale = expf(logf(kDiveStep) * in);
  const float turns = -spin_angle(f.t, dive_own, true, 2);
  const float sn = sinf(turns * 2 * kPi), cs = cosf(turns * 2 * kPi);
  glitter_begin(turns + cycle(f.t, 4000), f.t);  // the grins, like the sticker

  // While it rushes, cats, irises and rings are neon that is about equally bright: else the dark
  // pupils flying past would flicker.
  const float glow = f.drop_s < kRushS ? (0.5f + 0.5f * f.force) * smooth(0, 0.06f, f.drop_s) * (1 - smooth(0.75f * kRushS, kRushS, f.drop_s)) : 0;
  const float hot  = glow * min(1.0f, 1.6f * f.hit);
  s_dv.rush = (int32_t)(32 * glow);
  if (glow > 0 || s_dv.tinted) dive_shade(glow, hot);
  s_dv.tinted = glow > 0;
  if (s_dv.rush) {
    s_dv.back[0] = rgb(mix({0, 0.6f, 1}, {0, 1, 1}, hot));
    s_dv.back[1] = rgb(mix({1, 0.3f, 1}, {1, 1, 1}, hot));
    const uint16_t teeth = rgb(mix({1, 0.42f, 0}, {1, 1, 0.5f}, hot));
    for (auto& grin : s_gt.grin) grin = mix(grin, teeth, s_dv.rush * 3 >> 2);
  }

  s_dv.near     = s_side < 0 ? 0 : 1;
  s_dv.eye_x[0] = (int32_t)(kDiveX * 256);
  s_dv.eye_x[1] = (int32_t)((LOGO_MIRROR - kDiveX) * 256);
  const float ex = s_dv.eye_x[s_dv.near] / 256.0f - HALF, ey = kDiveY - HALF;
  s_dv.next_x = (int32_t)((s_dv.eye_x[1 - s_dv.near] - s_dv.eye_x[s_dv.near]) * 256 * kDiveStep);

  // The fixed point, from the middle of the display.
  const float fx = ex * kDiveStep / (kDiveStep - 1), fy = ey * kDiveStep / (kDiveStep - 1);
  float size = scale;
  for (int i = 0; i < 3; i++, size /= kDiveStep) {
    DiveCat& c = s_dv.cat[i];
    float hue = dive_hue(n + i);
    if (slid < 1) hue += (dive_hue(n + i + 6 * cats - cats) - hue) * slid;
    dive_cat(c, size, hue, glow, hot, fx, fy, sn, cs);
    const float px = 2 * (fx + (ex - fx) * size), py = -2 * (fy + (ey - fy) * size);
    c.cx = (int32_t)lroundf(px * cs - py * sn);
    c.cy = (int32_t)lroundf(py * cs + px * sn);
    // Blinks only while its whole face can be seen; now and then the other eye winks.
    const float seen = smooth(0.5f, 0.9f, size) * (1 - smooth(1.2f, 1.6f, size));
    const float open = 1 - (1 - f.open / 256.0f) * seen;
    const float wink = i == 0 && rnd(own * 4 + 301) < 0.5f ? smooth(0.03f, 0.05f, in) * (1 - smooth(0.11f, 0.14f, in)) : 0;
    c.open[s_dv.near]     = (int32_t)(256 * open);
    c.open[1 - s_dv.near] = (int32_t)(256 * open * (1 - wink));
  }

  s_dv.roll = (int32_t)(turns * 4096);
  s_dv.ring = turn(f.t, 2000) + (int32_t)(4096 * drop_turn(f, drop_part(f, 5), kRushS));
}

// Rings that fly outwards behind the cat. x, y: position on the logo, 1/256 pixels.
static inline uint16_t dive_rings(const DiveCat& c, int32_t x, int32_t y) {
  if (c.glow == 0) return dim(s_dv.back[0], s_dv.rush);
  int32_t r, a;
  to_polar((x - HALF * 256) * 27 >> 12, (y - HALF * 256) * 27 >> 12, &r, &a);
  const int32_t wave = isin(s_log[r > 1023 ? 1023 : r] * 14 - s_dv.ring + a * 2);  // twisted
  const uint16_t own = wave <= 0 ? 0 : dim(s_hue[(c.hue + 100 + (r >> 3)) & 255], (wave * c.glow >> 14) * 6 >> 3);
  return s_dv.rush ? mix(own, s_dv.back[wave > 0], s_dv.rush) : own;
}

// What is black otherwise, only gets a bit darker in hyperspeed. light: 0 .. 32
static inline int32_t dive_line(int32_t light) { return light + ((32 - light) * s_dv.rush * 26 >> 10); }

static inline uint16_t dive_px(const Px& p) {
  uint32_t light = 32;
  int32_t  side  = 0;  // offset of the cats in the pupil that the camera does not dive into
  for (int i = 0; i < 3; i++) {
    const DiveCat& c = s_dv.cat[i];
    if (!c.on) return 0;
    // Position on the logo, 1/256 pixels from the top left.
    const int32_t x = (c.x0 + p.x * c.mc + p.y * c.ms - side) >> 8;
    const int32_t y = (c.y0 - p.y * c.mc + p.x * c.ms) >> 8;
    if ((uint32_t)(x - 1024) >= (FX_SIZE - 8) * 256 || (uint32_t)(y - 1024) >= (FX_SIZE - 8) * 256) {
      return dim(dive_rings(c, x, y), light);
    }
    // Close up most pixels are in the pupil, and that is quick to see.
    if (c.close) {
      const int32_t dx = (x - s_dv.eye_x[s_dv.near]) >> 4, dy = (y - (int32_t)(kDiveY * 256)) >> 4;
      if ((uint32_t)(dx + 256) < 512 && (uint32_t)(dy + 256) < 512 && dx * dx + dy * dy < kDiveClear) continue;
    }
    // The black of the outlines is interpolated and sharpened, so they stay smooth close up.
    const int     size = FX_SIZE >> c.shift;
    const int32_t u = (x >> c.shift) - 128, v = (y >> c.shift) - 128;
    const uint8_t* q = c.map + (v >> 8) * size + (u >> 8);
    const uint32_t t = q[((v & 128) ? size : 0) + ((u >> 7) & 1)], m = t >> 5;
    if ((q[0] | q[1] | q[size] | q[size + 1]) & 31) {  // else: inside an area
      const int32_t fu = (u & 255) >> 3, fv = (v & 255) >> 3;
      const int32_t a = (q[0] & 31) * 32 + ((q[1] & 31) - (q[0] & 31)) * fu;
      const int32_t b = (q[size] & 31) * 32 + ((q[size + 1] & 31) - (q[size] & 31)) * fu;
      int32_t dark = a * 32 + (b - a) * fv;  // 0 .. 31744
      if (m != LOGO_GRIN) dark = clampi(((dark - 15872) * c.sharp >> 8) + 15872, 0, 31744);
      light = light * dive_line(32 - (dark * 33 >> 15)) >> 5;
      if (light == 0) return 0;
    }
    switch (m) {
      case LOGO_FUR:  return light == 32 ? c.fur : dim(c.fur, light);
      case LOGO_EAR:  return light == 32 ? c.ear : dim(c.ear, light);
      case LOGO_GRIN: {
        const int      row = s_st.cell[y >> 8] & 63;
        const uint16_t g   = s_gt.grin[s_gt.flake[row][(s_st.cell[x >> 8] + s_gt.shift[row]) & 63]];
        return light == 32 ? g : dim(g, light);
      }
      case LOGO_EYE:  break;
      default:        return dim(dive_rings(c, x, y), light);
    }

    const int e = x < HALF * 256 ? 0 : 1, sx = x >> 8;
    if (c.open[e] < 256 && s_st.top[sx] != 255) {
      const int32_t bottom = s_st.bottom[sx] + 1, top = s_st.top[sx] - 2;
      const int32_t below = y - (bottom * 256 - (bottom - top) * c.open[e]);
      if (below < -320) return dim(c.fur, light);
      if (below < 320) light = light * clampi(below >> 3, 0, 32) >> 5;  // edge of the lid
    }
    const int32_t dx = (x - s_dv.eye_x[e]) >> 2, dy = (y - (int32_t)(kDiveY * 256)) >> 2;  // 1/64
    const int32_t gx = (dx + (e ? kDiveGlintX : -kDiveGlintX)) >> 2, gy = (dy - kDiveGlintY) >> 2;
    const int32_t g  = gx * gx + gy * gy;
    if (g < kDiveGlint) return dim(s_dv.rush ? mix(0xFFFF, s_dv.back[1], s_dv.rush) : 0xFFFF, light);
    if (g < kDiveGlint * 5 >> 1) return dim(s_dv.back[0], light * s_dv.rush >> 5);
    static constexpr int32_t k = (int32_t)(65536 / (kDiveR * kDiveR));
    const int32_t d = ((dx * dx + dy * dy) >> 4) * k >> 8;  // 65536 = edge
    if (d >= 65536) {
      int32_t r, a;
      const int other = e != s_dv.near;  // seen only from afar, does not have to be exact
      to_polar(other ? dx * 3 >> 5 : (p.x - c.cx) * c.zoom >> 4,
               other ? -dy * 3 >> 5 : (p.y - c.cy) * c.zoom >> 4, &r, &a);
      if (!other) a -= s_dv.roll;
      if (e) a = 2048 - a;  // the eyes mirror each other
      const int row = r * c.ring[other] >> 16;
      if (!c.iris) return 0;
      const uint16_t color = s_dv.shade[c.iris[(row < c.iris_rows ? row : c.iris_rows - 1) * (kIrisCols >> c.fine) +
                                               ((a & 4095) >> (3 + c.fine))]];
      return dim(color, light * dive_line(clampi((d - 65536) >> 8, 0, 32)) >> 5);  // dark edge
    }
    // Into the pupil: the next cat. The edge throws a shadow on it.
    light = light * dive_line(clampi((65536 - d) >> 8, 0, 32)) >> 5;
    if (side) return 0;  // too small to see
    if (e != s_dv.near) side = s_dv.next_x;
  }
  return 0;
}

// --- Eyes that dance to the count ------------------------------------------
// What they do comes from the place in the phrase of 32 beats, which both eyes know: a push on
// every beat, a figure every 4, 8 or 16 beats, tension in the last bar, and a drop of their own.
// Without music the count goes on by itself, quietly and without the pushes.

static struct {
  float dt;       // seconds since the picture before
  float pos;      // 0 .. 32
  float phase;    // of the beat, 0 .. 1
  float on;       // 0 .. 1: there is a kick
  float kick;     // 0 .. 1: jumps up on the beat and fades
  float one;      // the same, only on the 1 of a bar, and longer
  float tension;  // 0 .. 1: rises over the last bar of a phrase, let go on the 1
  uint32_t real;
} s_beat;

static void beat_begin(const FxFrame& f) {
  auto& b = s_beat;
  const int32_t passed = (int32_t)(f.real - b.real);
  b.dt    = s_first || passed < 0 || passed > 500 ? 0.03f : passed / 1000.0f;
  b.real  = f.real;
  b.pos   = f.count >= 0 ? min(f.count, 31.999f) : 32 * cycle(f.real, 32 * 640);
  b.phase = b.pos - floorf(b.pos);
  b.on    = f.groove;
  const float bar = fmodf(b.pos, 4);
  b.kick  = b.on * smooth(0, 0.07f, b.phase) * expf(-4.5f * b.phase) * (1 - smooth(0.8f, 1, b.phase));
  b.one   = b.on * smooth(0, 0.07f, bar) * expf(-1.8f * bar);
  b.tension = b.on * (b.pos >= 28 ? smooth(28, 31.9f, b.pos) : 1 - smooth(0, 0.4f, b.pos));
}

// Counts up by 1 every so many beats. It moves within half a beat and arrives on the beat.
static float arrive(int beats) {
  const float n = s_beat.pos / beats, whole = floorf(n);
  return whole + smooth(beats - 0.5f, beats, (n - whole) * beats);
}
// There and back again within a phrase: 0 .. top .. 0, for steps that go up to 2 * top.
static float there_and_back(float step, float top) { return step <= top ? step : 2 * top - step; }

// Follows a value exactly, but glides where it jumps: when the count is corrected or the music
// starts. Both eyes end up at the same place. most: by so much it may change within one picture.
// lap: the value starts over after so much, 0 = never.
struct Glide {
  float last, off;
  float operator()(float to, float most, float lap = 0) {
    const auto near = [lap](float d) { return lap > 0 ? d - lap * roundf(d / lap) : d; };
    if (s_first) last = to, off = 0;
    off *= expf(-s_beat.dt / 0.25f);
    if (fabsf(near(to + off - last)) > most) off = near(last - to);
    return last = to + off;
  }
};

// 1 for most of the sec seconds after the drop, then back to 0. Weaker and shorter after a small one.
static float blaze(const FxFrame& f, float sec) {
  sec *= 0.4f + 0.6f * f.force;
  return f.drop_s >= sec ? 0 : f.force * smooth(0, 0.06f, f.drop_s) * (1 - smooth(0.6f * sec, sec, f.drop_s));
}

// --- Equalizer iris ----------------------------------------------------------
// The spectrum as rings of LEDs around the pupil: bass on one side, highs on the other, mirrored.
//   beat      the bass bars shoot up, and the push runs on to the highs
//   4 beats   the iris turns on by a quarter, for 16 beats one way, then back
//   8 beats   the next colors
//   last bar  everything fills up
//   drop      all LEDs burn in neon, in rings that race outwards

static constexpr int kEqBars = 24, kEqLeds = 10;
static struct {
  int32_t  turn;
  int32_t  lit[kEqBars];   // LEDs that are on
  int32_t  cap[kEqBars];   // the highest one of the last moments, stays a bit longer
  uint16_t led[kEqLeds], off[kEqLeds], top[kEqLeds];
  uint16_t ring;
  int32_t  ring_r;
  float    peak[kEqBars];
  Glide    angle, color;
} s_eq;

static void equalizer_begin(const FxFrame& f) {
  static constexpr float kBurstS = 3.6f;
  auto& e = s_eq;
  beat_begin(f);
  const auto& b = s_beat;
  const float burst = blaze(f, kBurstS), hit = min(1.0f, 1.5f * f.hit);
  e.turn = (int32_t)(4096 * s_side * (e.angle(there_and_back(arrive(4), 4) / 4, 0.2f) + drop_turn(f, drop_part(f, 2), kBurstS)));

  for (int i = 0; i < kEqBars; i++) {
    const float x = i / (kEqBars - 1.0f), at = 3 * x;
    const int   band = min(2, (int)at);
    const float level = f.level[band] + (f.level[band + 1] - f.level[band]) * (at - band);
    // Neighbors differ, as in a real spectrum, and change with every half beat.
    const uint32_t half = (uint32_t)(2 * b.pos);
    const float rough = 0.55f + 0.45f * rnd(half * 53 + i);
    const float wave  = 0.20f + 0.08f * fsin(x * 1.5f - cycle(f.t, 3700)) + 0.06f * fsin(x * 2.5f + cycle(f.t, 5300));
    const float push  = (x - 1.15f * b.phase) / 0.13f;
    float high = wave + 0.50f * level * rough + 0.55f * b.kick * expf(-5 * x) +
                 0.28f * b.on * (1 - 0.6f * b.phase) * expf(-push * push) + 0.30f * b.tension;
    high = max(high, burst * 1.1f);
    // LEDs fall one after the other, they do not jump.
    static float shown[kEqBars];
    if (s_first) shown[i] = high, e.peak[i] = 0;
    shown[i]  = max(high, shown[i] - 3.2f * b.dt);
    e.peak[i] = max(min(shown[i], 1.0f), e.peak[i] - 0.45f * b.dt);
    e.lit[i]  = clampi((int32_t)lroundf(shown[i] * kEqLeds), 1, kEqLeds);
    e.cap[i]  = max(e.lit[i], (int32_t)lroundf(e.peak[i] * kEqLeds)) - 1;
  }

  // From the pupil to the rim.
  static const struct { float from, to; } k_hues[] = {{0.40f, -0.04f}, {0.50f, 0.90f}, {0.17f, -0.14f}, {0.74f, 0.46f}};
  const float pal = e.color(arrive(8), 0.5f, 4), whole = floorf(pal);
  const auto &p = k_hues[(int)whole & 3], &q = k_hues[((int)whole + 1) & 3];
  const float run = drop_turn(f, drop_part(f, 5), kBurstS);
  for (int i = 0; i < kEqLeds; i++) {
    const float x = i / (kEqLeds - 1.0f);
    const Color own  = mix(hsv(p.from + (p.to - p.from) * x, 1, 1), hsv(q.from + (q.to - q.from) * x, 1, 1), pal - whole);
    const Color fire = mix(neon_wheel(0.12f * i - run), {1, 1, 1}, hit);
    e.led[i] = rgb(mix(own, fire, burst));
    e.off[i] = rgb(mix({0.055f, 0.035f, 0.11f}, fire, burst));
    e.top[i] = rgb(mix(mix(own, {1, 1, 1}, 0.65f), fire, burst));
  }
  e.ring   = rgb(mix(mix(hsv(p.from, 0.9f, 0.8f), {1, 1, 1}, 0.8f * b.kick), {1, 1, 1}, burst));
  e.ring_r = 226 + (int32_t)(34 * b.kick);
}

static inline uint16_t equalizer_px(const Px& p) {
  const auto& e = s_eq;
  if (p.r < 294) {
    const int32_t d = abs(p.r - e.ring_r);
    return d < 26 ? dim(e.ring, 32 - d * 32 / 26) : 0;
  }
  const int32_t led = (p.r - 294) * kEqLeds, n = led / 730;  // 730 / 1024 of the radius
  if (n >= kEqLeds || led - n * 730 < 190) return 0;
  const int32_t from_top = abs(((p.a + e.turn + 1024) & 4095) - 2048) * kEqBars;  // 2048 per bar
  if (abs((from_top & 2047) - 1024) > 780) return 0;
  const int32_t bar = min(from_top >> 11, (int32_t)kEqBars - 1);
  return n < e.lit[bar] ? e.led[n] : n == e.cap[bar] ? e.top[n] : e.off[n];
}

// --- Alice vortex --------------------------------------------------------------
// Down the rabbit hole: an endless twisted chessboard. The two eyes twist against each other.
//   beat      a jolt forwards, and the hole opens
//   8 beats   the twist swings to one side and back
//   16 beats  it turns one way, then the other
//   last bar  winds up, and springs back on the 1
//   drop      a fall: the tiles smear into a neon spiral until it slows down again

static struct {
  Glide swing, turn, jolt, hue;
} s_vo;

static void vortex_begin(const FxFrame& f) {
  static constexpr float kFallS = 3.8f;
  static constexpr int   kPairs = 6, kLap = 56;  // tiles; the colors repeat after as many
  auto& v = s_vo;
  beat_begin(f);
  const auto& b = s_beat;
  // After a small drop the tiles stay, half a smear is only gray.
  const float fall = blaze(f, kFallS), smear = f.force >= 1 ? fall : 0, hit = min(1.0f, 1.5f * f.hit);
  const float jolt   = v.jolt(0.7f * b.on * (smooth(0, 0.45f, b.phase) - b.phase), 0.5f);
  const float travel = kLap * cycle(f.t, kLap * 250) + jolt + drop_turn(f, f.force < 1 ? 0 : kLap, kFallS);
  const float swing  = v.swing(0.5f * fsin(b.pos / 8), 0.25f) + 0.25f * b.one + 0.8f * b.tension + 2.4f * fall;
  const float around = v.turn(there_and_back(b.pos / 16, 1) / 3, 0.1f) + drop_turn(f, drop_part(f, 1, 0.5f), kFallS);
  const float hole   = 0.07f + 0.05f * b.kick + 0.05f * b.one;
  const float hue    = v.hue(there_and_back(arrive(8), 2) * 0.10f, 0.08f);
  for (int i = 0; i < kVoRings; i++) {
    auto& o = s_mem.vortex[i];
    const float r = (i + 0.5f) / kVoRings, z = r + 0.14f;
    const float at = 3.5f / z + travel;                      // in tiles
    const float px = 3.5f / (z * z) / HALF;                  // tiles per pixel
    const float in = at / 2 - floorf(at / 2);
    const float tri = (in < 0.5f ? in : 1 - in) * 4 - 1;     // -1 .. 1 .. -1
    o.depth = (int16_t)(16 * (1 - smear) * min(1.0f, max(-1.0f, tri / max(1.5f * px, 0.05f))));
    o.smear = (int16_t)(16 * smear);
    const float twist = swing * (1.15f - r) + 0.55f / (r + 0.35f);  // radians
    o.off  = (int32_t)(s_side * 4096 * kPairs * (twist / (2 * kPi) + around));
    o.gain = (int16_t)min(4096.0f, r * 1024 * 2.6f);
    const float fog = smooth(hole, hole + 0.55f - 0.35f * fall, r) * (0.92f + 0.08f * b.kick);
    const Color own = hsv(0.86f + at / kLap + hue, 0.92f, 0.92f);
    o.light = rgb(mix({0, 0, 0}, mix(mix(own, {1, 0.2f, 0.7f}, fall), {1, 1, 1}, hit), fog));
    o.dark  = rgb(mix({0, 0, 0}, mix(mix({0.01f, 0.12f, 0.16f}, {0.05f, 0.52f, 1}, fall), {1, 1, 0}, hit), fog));
  }
}

static inline uint16_t vortex_px(const Px& p) {
  const auto&   o  = s_mem.vortex[p.r >> 1];
  const int32_t ph = (p.a * 6 + o.off) & 4095;
  const int32_t a  = clampi(((ph < 2048 ? ph : 4096 - ph) - 1024) * o.gain >> 14, -16, 16);
  return mix(o.dark, o.light, 16 + clampi(a * (o.depth + o.smear) >> 4, -16, 16));
}

// --- Event horizon ---------------------------------------------------------------
// A black hole with a glowing disk. The picture is made as heat in polar coordinates, distance from
// the edge of the hole by angle, and a palette turns the heat into color.
//   beat      the hole swells, the streaks get longer
//   4 beats   a wave of light runs out through the disk on the 1
//   8 beats   the disk tilts around once
//   16 beats  from gold to violet and back
//   last bar  everything falls inwards, and flies out again on the 1
//   no kick   the hole eats nearly all of the disk
//   drop      it collapses and explodes: a white-hot core, a shock front, whirling neon

static constexpr int kHoStep = 12;  // a row is 12/1024 of the radius
static struct {
  int32_t  core;
  Glide    tilt, hue;
} s_ho;

static void heat_up(int row, int col, int32_t heat) {
  uint8_t& h = s_mem.hole.heat[row][col & (kHoCols - 1)];
  h = (uint8_t)min((int32_t)255, h + heat);
}

static void horizon_begin(const FxFrame& f) {
  static constexpr float kNovaS = 4;
  auto& h = s_ho;
  beat_begin(f);
  const auto& b = s_beat;
  const float nova = blaze(f, kNovaS), hit = min(1.0f, 1.4f * f.hit);
  const float gone = f.drop_s < kNovaS ? f.force * smooth(0, 0.05f, f.drop_s) * (1 - smooth(1.4f, 3.4f, f.drop_s)) : 0;
  const float core = (410 + 52 * b.kick + 36 * b.tension + 250 * f.calm) * (1 - gone);
  h.core = (int32_t)core;

  // The disk is an ellipse around the round hole, brighter where it comes towards us.
  const float tilt = h.tilt(b.pos / 16, 0.1f, 0.5f), flat = (0.24f + 0.10f * b.one) * (1 - 0.7f * nova);
  uint8_t beam[256];
  for (int i = 0; i < 256; i++) {
    const float c = fcos(2 * (i / 256.0f - s_side * tilt));
    s_mem.hole.bend[i] = (int16_t)(65536.0f / kHoStep * (1 - flat * c));
    beam[i]   = (uint8_t)(200 + 55 * (1 - nova) * fcos(i / 256.0f - s_side * tilt));
  }

  // The ring of light at the edge, then the glow of the disk, the wave of a bar, the front of the drop.
  const float bar = fmodf(b.pos, 4), wave = bar < 2 ? 60 + 440 * bar : -1000;
  const float wave_light = 95 * b.on * (1 - smooth(0.8f, 2, bar)), front = 1500 * f.drop_s;
  const float thin = 1 - 0.6f * f.calm;
  for (int row = 0; row < kHoRows; row++) {
    const float d = (row + 0.5f) * kHoStep, w = (d - wave) / 34, s = (d - front) / 110;
    float heat = 235 * expf(-d / 26) + (78 + 30 * b.kick) * expf(-d / (175 * thin));
    heat += wave_light * expf(-w * w);
    if (nova > 0) heat += nova * (120 * expf(-d / 420) + 190 * expf(-d / 150)) + (front < 1300 ? 200 * f.force * expf(-s * s) : 0);
    const int32_t v = (int32_t)min(255.0f, heat);
    for (int i = 0; i < kHoCols; i++) s_mem.hole.heat[row][i] = (uint8_t)(v * beam[i >> 1] >> 8);
  }

  // Streaks: inside they are faster, a head with a tail that spirals outwards.
  const float pull = 1 - 0.45f * b.tension;
  for (int i = 0; i < 22; i++) {
    const float orbit = 0.08f + 0.92f * ((i * 7 % 22) + 0.5f * rnd(i + 40)) / 22;
    const float d     = (30 + 430 * orbit * (1 + 0.35f * nova)) * pull * thin;
    const int   head  = (int)(kHoCols * (rnd(i + 70) + drop_turn(f, drop_part(f, 6 - (int)(3 * orbit)), kNovaS))) + (turn(f.t, 2600 + (int)(5200 * orbit)) >> 3);
    const int   length = (int)((70 + 90 * rnd(i + 11)) * (1 + 0.5f * b.kick) + 260 * nova);
    const float light = (95 + 75 * rnd(i + 23)) * (1 + 0.35f * b.kick) * (1 - 0.45f * nova);
    for (int j = 0; j < length; j++) {
      const float   at   = (d + 0.12f * j) / kHoStep;
      const int     row  = (int)at;
      const float   tail = 1 - (float)j / length, part = at - row;
      const int32_t heat = (int32_t)(light * tail * min(1.0f, j / 4.0f));
      if (row + 2 >= kHoRows || row < 0) break;
      const int col = s_side * (head - j);
      heat_up(row, col, (int32_t)(heat * (1 - part)));
      heat_up(row + 1, col, heat);
      heat_up(row + 2, col, (int32_t)(heat * part));
    }
  }

  // Black, deep, full color, hot, white.
  static const Color k_gold[] = {{0, 0, 0}, {0.42f, 0.02f, 0.05f}, {1, 0.33f, 0}, {1, 0.80f, 0.30f}, {1, 1, 0.95f}};
  static const Color k_violet[] = {{0, 0, 0}, {0.16f, 0, 0.45f}, {0.80f, 0.10f, 1}, {1, 0.60f, 0.95f}, {1, 1, 1}};
  static const Color k_nova[] = {{0.10f, 0, 0.30f}, {0.10f, 0.25f, 1}, {1, 0.15f, 0.80f}, {1, 0.75f, 0.85f}, {1, 1, 1}};
  const float violet = f.count < 0 ? 0 : there_and_back(arrive(16), 1), part = h.hue(violet, 0.5f);
  for (int i = 0; i < 256; i++) {
    const float at = i / 64.0f, in = at - (int)at;
    const int   k = (int)at;
    const auto  pick = [&](const Color* c) { return mix(c[k], c[min(k + 1, 4)], in); };
    s_mem.hole.color[i] = rgb(mix(mix(mix(pick(k_gold), pick(k_violet), part), pick(k_nova), nova), {1, 1, 1}, hit * min(1.0f, 0.15f + 0.4f * at)));
  }
}

static inline uint16_t horizon_px(const Px& p) {
  const auto&   h = s_ho;
  const int32_t d = p.r - h.core;
  if (d < 0) return 0;
  const int32_t row = d * s_mem.hole.bend[p.a >> 4] >> 16;
  return s_mem.hole.color[row < kHoRows ? s_mem.hole.heat[row][p.a >> 3] : 0];
}

// --- Ping pong -------------------------------------------------------------------
// Light that jumps from eye to eye: both on the 1 of a bar, then left, right, left, in the next
// bar right, left, right.
//   8 beats   the next shape in the flash
//   last bar  the ring closes in
//   no music  a glowing ball goes to and fro between the eyes
//   drop      both stay lit: neon rings race out of them, then the game starts again
//
// One flash per beat over both eyes together. The detector stops at 152 beats per minute and
// kPingPauseMs holds in any case, so that is always less than three per second.

static constexpr uint32_t kPingPauseMs = 350;
static struct {
  uint16_t shape;        // color of rays and ring
  int32_t  light;        // of the flash, 0 .. 32
  int32_t  ring, wide;
  int32_t  rays, turn;   // number, angle
  uint16_t rest;         // the ring between the flashes
  int32_t  rest_r;
  int32_t  ball_x, ball; // place, light 0 .. 32
  int      beat;         // the last one that was seen
  int      lit;          // the beat of the latest flash
  uint32_t lit_ms;
} s_pi;

// Does this eye flash on that beat of the phrase?
static bool ping_mine(int beat) {
  const int in = beat & 3, bar = beat >> 2;
  return in == 0 || ((in + bar) & 1) == (s_side < 0 ? 1 : 0);
}

static void ping_begin(const FxFrame& f) {
  static constexpr float kRallyS = 3.6f;
  auto& g = s_pi;
  beat_begin(f);
  const auto& b = s_beat;
  if (s_first) g.beat = -1, g.lit_ms = f.real - 10000;
  const int beat = (int)b.pos;
  // Both eyes count every flash, also those of the other one.
  if (beat != g.beat && f.count >= 0 && b.on > 0.25f && b.phase < 0.4f && f.real - g.lit_ms >= kPingPauseMs) {
    g.lit    = beat;
    g.lit_ms = f.real;
  }
  g.beat = beat;
  const float age = (f.real - g.lit_ms) / 1000.0f, left = max(0.0f, 1 - age / 0.24f);
  const float rally = blaze(f, kRallyS), hit = min(1.0f, 1.5f * f.hit);
  const float flash = ping_mine(g.lit) ? left * left * (3 - 2 * left) * (1 - rally) : 0;
  const bool  both  = (g.lit & 3) == 0;
  const Color pink = {1, 0.11f, 0.97f}, cyan = {0, 0.96f, 1}, white = {1, 1, 1};
  const Color mine = s_side < 0 ? pink : cyan;

  const float run = drop_turn(f, drop_part(f, 9), kRallyS);
  for (int i = 0; i < 256; i++) {
    const float r = i / 256.0f;
    const Color lamp = mix(white, both ? mix(mine, white, 0.75f) : mine, smooth(0.05f, 0.45f, r));
    Color c = mix({0, 0, 0}, lamp, flash * (1 - 0.85f * smooth(0.45f, 1, r)));
    if (rally > 0) {
      // Pink and azure are about equally bright, so the rings do not flicker.
      const float wave = 0.5f + 0.5f * fsin(3.2f * sqrtf(r) - run);
      const Color ring = mix({1, 0.2f, 0.7f}, {0.05f, 0.52f, 1}, smooth(0.25f, 0.75f, s_side < 0 ? wave : 1 - wave));
      c = mix(c, mix(ring, white, max(hit, 1 - smooth(0.02f, 0.16f, r))), rally);
    }
    s_mem.ping[i] = rgb(c);
  }
  static const uint8_t k_rays[] = {4, 8, 6, 12};
  g.light = (int32_t)(32 * flash);
  g.shape = 0xFFFF;
  g.ring  = (int32_t)(1024 * (0.32f + 0.62f * smooth(0, 0.22f, age)));
  g.wide  = 14 + (int32_t)(26 * flash);
  g.rays  = k_rays[(g.lit >> 3) & 3];
  g.turn  = s_side * (g.lit & 7) * 512;
  // At rest.
  const float idle = 1 - b.on;
  g.rest   = rgb(mix({0, 0, 0}, mine, 0.16f + 0.10f * idle));
  g.rest_r = (int32_t)(1024 * (0.86f - 0.45f * b.tension + 0.02f * fsin(cycle(f.t, 3000)) * idle));
  // -1 .. 1 over both eyes; each one shows its half.
  const float way = cycle(f.t, 3800), x = 1.72f * (fabsf(4 * way - 2) - 1);
  g.ball_x = (int32_t)(240 * (x - s_side));
  g.ball   = (int32_t)(32 * idle * (1 - rally));
}

static inline uint16_t ping_px(const Px& p) {
  const auto&    g = s_pi;
  const uint16_t c = s_mem.ping[p.r >> 2];
  if (g.light) {
    const int32_t sector = 4096 / g.rays;
    const int32_t off = abs(((p.a + g.turn + sector / 2) & 4095) % sector - sector / 2) * p.r >> 9;  // from the ray
    const int32_t d = min(off - 2, abs(p.r - g.ring) - g.wide);
    if (d < 12 && p.r < 1000) return d <= 0 ? mix(c, g.shape, g.light) : mix(c, g.shape, g.light * (12 - d) / 12);
    return c;
  }
  if (g.ball) {
    const int32_t dx = p.x - g.ball_x, d2 = dx * dx + p.y * p.y;
    if (d2 < 72 * 72) {
      const int32_t near = 32 - d2 * 32 / (72 * 72);
      const uint32_t light = (uint32_t)(g.ball * (d2 < 30 * 30 ? 32 : near * near >> 6) >> 5);
      return dim(d2 < 30 * 30 ? 0xFFFF : g.rest, light) | (d2 < 30 * 30 ? 0 : dim(rgb(255, 200, 255), light));
    }
  }
  const int32_t d = abs(p.r - g.rest_r);
  return d < 12 ? c | dim(g.rest, 32 - d * 32 / 12) : c;
}

// --- Oscilloscope -------------------------------------------------------------------
// A line of phosphor through the eye, with an echo. The bands bend it.
//   beat      it kicks out as far as it can, a wave that runs from the middle to both ends
//   8 beats   the next figure: level, tilted, doubled and mirrored, tilted the other way
//   16 beats  from green to cyan and back
//   last bar  it trembles more and more
//   drop      it bursts into five neon lines that fill the eye and find together again

static struct {
  int      count;
  int32_t  cs, sn;
  uint16_t grid, back;
  Glide    tilt, twin, hue;
} s_sc;

// Height of the line, -1 .. 1, at u = -1 .. 1.
static float scope_wave(const FxFrame& f, float u, float slow, float fast, float ago, float wild) {
  const auto& b = s_beat;
  const float win = 1 - u * u;
  float y = (0.05f + 0.10f * f.level[0]) * fsin(0.7f * u + slow) + (0.02f + 0.11f * f.level[1]) * fsin(1.7f * u - fast) +
            0.09f * f.level[2] * fsin(3.6f * u + 2 * slow) + 0.05f * f.level[3] * fsin(8.5f * u - 3 * fast) +
            0.17f * b.tension * fsin(5.5f * u + 4 * fast) + 0.34f * wild * fsin(1.5f * u + fast);
  const float phase = b.phase - ago;
  if (b.on > 0.01f && phase > 0) {
    const int   beat = (int)b.pos;
    const float high = ((beat & 3) == 0 ? 1.5f : 1.1f) * (1 - 0.75f * wild) * b.on * smooth(0, 0.05f, phase) * expf(-3.6f * phase);
    const float off  = (fabsf(u) - 0.75f * phase) / 0.24f;
    y += high * (beat & 1 ? -1 : 1) * fcos(3.1f * u) * expf(-off * off);
  }
  y *= win;
  return 1.1f * y / sqrtf(1 + y * y * 0.6f);  // stays on the display
}

static void scope_line(int n, const float* y) {
  float before = y[0];
  for (int i = 0; i < kScCols; i++) {
    const float at = y[i], slope = at - before;
    auto& q = s_mem.scope.line[n][i];
    q.from = (int16_t)(4 * min(at, before));
    q.to   = (int16_t)(4 * max(at, before));
    q.thin = (int16_t)(256 / sqrtf(1 + slope * slope));
    before = at;
  }
}

static void scope_begin(const FxFrame& f) {
  static constexpr float kBurstS = 3.8f;
  auto& s = s_sc;
  beat_begin(f);
  const auto& b = s_beat;
  const float burst = blaze(f, kBurstS), hit = min(1.0f, 1.4f * f.hit);
  static const float k_tilt[] = {0, 1, 0, -1}, k_twin[] = {0, 0, 1, 0};
  const float step = arrive(8), part = step - floorf(step);
  const int   now = (int)step & 3, next = (now + 1) & 3;
  const bool  music = f.count >= 0;
  const float tilt = s.tilt(music ? k_tilt[now] + (k_tilt[next] - k_tilt[now]) * part : 0, 0.5f) * 0.085f +
                     drop_turn(f, drop_part(f, 0.5f, 0.5f), kBurstS);
  const float twin = s.twin(music ? k_twin[now] + (k_twin[next] - k_twin[now]) * part : 0, 0.5f);
  s.cs = (int32_t)(1024 * fcos(tilt * s_side));
  s.sn = (int32_t)(1024 * fsin(tilt * s_side));

  const float slow = cycle(f.t, 2900), fast = cycle(f.t, 1300);
  const float wild = burst * (0.6f + 0.4f * expf(-3 * b.phase));
  float* const line = s_mem.scope.now;
  float* const echo = s_mem.scope.echo;
  s.count = burst > 0 ? kScTraces : 2;
  for (int i = 0; i < kScCols; i++) {
    const float u = s_side * (i - (kScCols - 1) / 2.0f) / (kScCols / 2);
    line[i] = 200 * scope_wave(f, u, slow, fast, 0, wild);
    // The second line is the echo of the first one, or its reflection.
    const float late = 200 * scope_wave(f, u, slow - 0.05f, fast - 0.11f, 0.11f, wild);
    echo[i] = late + (-line[i] - late) * twin;
  }
  scope_line(0, line);
  scope_line(1, echo);
  if (burst > 0) {
    float* const y = s_mem.scope.y;
    for (int n = 0; n < kScTraces; n++) {
      // Two come from the pair above, all five spread out and flow back to the middle.
      const float place = 82 * (n == 0 ? 0 : n == 1 ? -1 : n == 2 ? 1 : n == 3 ? -2 : 2) * burst;
      for (int i = 0; i < kScCols; i++) {
        const float u = (i - (kScCols - 1) / 2.0f) / (kScCols / 2);
        y[i] = (n == 1 ? echo[i] : n & 1 ? -line[i] : line[i]) + place * sqrtf(max(0.0f, 1 - u * u));
      }
      scope_line(n, y);
    }
  }

  const float hue = 0.42f + 0.10f * s.hue(music ? there_and_back(arrive(16), 1) : 0, 0.5f);
  for (int n = 0; n < kScTraces; n++) {
    const float own  = n == 0 ? 1 : n == 1 ? 0.30f + 0.70f * max(twin, burst) : burst;
    const Color tone = mix(hsv(hue, 1, 1), neon_wheel(n * 0.2f + cycle(f.real, 2000)), burst);
    const float wide = 5 + 4 * b.kick + burst;           // half the line, in units
    for (int i = 0; i < 64; i++) {
      const float d     = i * 0.75f;                         // units
      const float body  = 1 - smooth(wide * 0.55f, wide, d), halo = 0.38f * expf(-d / (11 + 6 * burst)) * (1 - i / 63.0f);
      const float white = n == 1 && twin < 0.5f && burst < 0.5f ? 0 : 0.85f * (1 - 0.7f * burst) * (1 - smooth(0, wide * 0.6f, d));
      s_mem.scope.glow[n][i] = rgb(mix({0, 0, 0}, mix(tone, {1, 1, 1}, white), own * max(body, halo)));
    }
  }
  s.back = rgb(mix(mix({0, 0, 0}, {0.16f, 0.03f, 0.42f}, burst), {1, 0.95f, 1}, 0.9f * hit));
  s.grid = rgb(mix(mix({0, 0, 0}, hsv(hue, 1, 1), 0.15f + 0.12f * b.one), {1, 1, 1}, 0.6f * max(hit, 0.3f * burst)));
}

static inline uint16_t scope_px(const Px& p) {
  const auto&   s = s_sc;
  const int32_t x = clampi(((p.x * s.cs + p.y * s.sn) >> 10) + kScCols / 2, 0, kScCols - 1);
  const int32_t y = (p.y * s.cs - p.x * s.sn) >> 8;  // 1/4 units
  uint16_t c = s.back;
  // The rim, the cross and its marks.
  const int32_t ax = abs(p.x), ay = abs(p.y), low = min(ax, ay), high = max(ax, ay);
  if (abs(p.r - 930) < 7 || low == 1 || (low < 10 && high % 40 < 2)) c = s.grid;
  int32_t best = 64, line = 0;
  for (int n = 0; n < s.count; n++) {
    const auto&   q = s_mem.scope.line[n][x];
    const int32_t d = max(max(q.from - y, y - q.to), (int32_t)0) * q.thin >> 8;
    // Units / 0.75 as in glow.
    if (d / 3 < best) best = d / 3, line = n;
  }
  if (best >= 64) return c;
  const uint16_t g = s_mem.scope.glow[line][best];
  // Light adds up.
  const uint32_t r = (c >> 11) + (g >> 11), gr = ((c >> 5) & 63) + ((g >> 5) & 63), bl = (c & 31) + (g & 31);
  return (uint16_t)((r > 31 ? 31 : r) << 11 | (gr > 63 ? 63 : gr) << 5 | (bl > 31 ? 31 : bl));
}

// --- Lines -----------------------------------------------------------------

static uint8_t s_fx = FX_NONE;

bool fx_can_spin(uint8_t fx) {
  return fx == FX_LASER || fx == FX_VINYL || fx == FX_STICKER || fx == FX_STICKER_BLACK ||
         fx == FX_TRIPPY || fx == FX_DISCO_GRIN || fx == FX_CAT_TUNNEL ||
         fx == FX_KITTIES || fx == FX_AURORA;
}

static float aurora_own(uint32_t t) {
  return s_side * cycle(t, 24000);
}

// A finger on this glass takes priority over its reflection from the peer.
// Keep the two streams separate so lifting one hand reveals the other.
struct ContactStream {
  FxContacts fingers;
  uint8_t fx;
  uint32_t t;
};
static ContactStream s_local, s_peer;

void fx_set_contacts(uint8_t fx, const FxContacts& fingers, bool remote, uint32_t t) {
  (remote ? s_peer : s_local) = {fingers, fx, t};
}

static FxContacts contacts(uint8_t fx, uint32_t t, bool* remote = nullptr) {
  if (remote) *remote = false;
  if (s_local.fx == fx && s_local.fingers.count) return s_local.fingers;
  // Lost release or radio link. A held contact is repeated every frame.
  if (s_peer.fx == fx) {
    FxContacts peer = s_peer.fingers;
    if (peer.count && t - s_peer.t >= 350) peer = {0, {}, s_peer.t + 350};
    if (remote) *remote = peer.count != 0;
    if (peer.count || s_local.fx != fx || t - peer.changed < t - s_local.fingers.changed) return peer;
  }
  if (s_local.fx == fx) return s_local.fingers;
  return {};
}

Spread::Node* fx_gaze_nodes() {
  s_fx = FX_NONE;  // the design before has to start over
  return s_mem.gaze;
}

FxGaze fx_gaze(uint32_t t, uint32_t real) {
  bool remote;
  const FxContacts fingers = contacts(FX_NONE, t, &remote);
  s_hand.update(FX_NONE, fingers, remote, real);
  return gaze_at_hand();
}

void fx_begin_frame(uint8_t fx, const FxFrame& f) {
  make_tables();
  s_side = g_eye_side == EYE_SIDE_LEFT ? -1 : 1;
  const bool firstFrame = s_first = fx != s_fx;
  if (firstFrame) {
    s_fx        = fx;
    // s_mem and s_own belong to someone else now.
    s_sy.loaded = s_sy.next = -1;
    s_st.ready = s_ki.ready = s_la.running = false;
    memset(&s_own, 0, sizeof(s_own));  // so nothing in it is ready
    s_sp.mode = SPIN_OFF;
  }
  bool remote;
  const FxContacts fingers = contacts(fx, f.t, &remote);
  if (fx_tracks_fingers(fx)) s_hand.update(fx, fingers, remote, f.real);  // not faster at a drop
  switch (fx) {
    case FX_GLITCH_ALMOND: almond_begin(f); break;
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
    case FX_TRIPPY:  trippy_begin(f);  break;
    case FX_DISCO_GRIN: maw_begin(f);  break;
    case FX_CAT_TUNNEL: dive_begin(f); break;
    case FX_KITTIES: kitties_begin(f); break;
    case FX_EQUALIZER: equalizer_begin(f); break;
    case FX_VORTEX:  vortex_begin(f);  break;
    case FX_HORIZON: horizon_begin(f); break;
    case FX_PING_PONG: ping_begin(f);  break;
    case FX_SCOPE:   scope_begin(f);   break;
    case FX_PLASMA:
    case FX_DMT:
    case FX_STORM:
    case FX_DRAGON:
    case FX_CHROME: {
      s_mem.show.begin(fx, f, s_side, fingers, s_hand, firstFrame);
      break;
    }
    case FX_AURORA:
      s_mem.aurora.begin(f.t, f.song, f.column, s_side, spin_angle(f.t, aurora_own, true, 3), s_sin);
      break;
    case FX_MUSIC: fx_music_begin(); break;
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
    FX_PIXEL(disco_px),
    {laser_column, render_row<laser_px>},
    FX_PIXEL(tunnel_px),
    FX_PIXEL(hypno_px),
    FX_PIXEL(grin_px),
    FX_PIXEL(symbols_px),
    FX_PIXEL(kaleido_px),
    FX_PIXEL(vinyl_px),
    FX_PIXEL(acid_px),
    FX_PIXEL(sticker_px),
    FX_PIXEL(sticker_px),  // FX_STICKER_BLACK
    {almond_column, render_row<almond_px>},
    FX_PIXEL(trippy_px),
    {maw_column, maw_row},
    FX_PIXEL(dive_px),
    {kitties_column, kitties_row},
    FX_PIXEL(equalizer_px),
    FX_PIXEL(vortex_px),
    FX_PIXEL(horizon_px),
    FX_PIXEL(ping_px),
    FX_PIXEL(scope_px),
};
static_assert(sizeof(k_designs) / sizeof(k_designs[0]) == FX_SCOPE + 1, "one entry per FxId");

uint32_t fx_block_lines(uint8_t fx) {
  return fx == FX_AURORA || fx == FX_PLASMA || fx == FX_STORM ? RENDER_STRIP_LINES : 1;
}

void fx_render_line(bool column, uint16_t index, uint16_t* out, int core) {
  if (s_fx >= FX_PLASMA && s_fx <= FX_CHROME) {
    s_mem.show.render(s_fx, column, index, out, core);
    return;
  }
  if (s_fx == FX_AURORA) {
    s_mem.aurora.render(index, out, core);
    return;
  }
  if (s_fx == FX_MUSIC) {
    fx_music_render(column, index, out);
    return;
  }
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
