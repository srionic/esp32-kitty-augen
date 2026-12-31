#include "stage.h"

#include <Arduino.h>

#include "config.h"
#include "eye_gallery.h"
#include "eye_runtime.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "fx_eyes.h"
#include "music.h"

// The Arduino core builds with -Os; the pixel loops need speed.
#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

static constexpr uint32_t kDropMs    = 10000; // so long a drop is passed on

static DancePose s_pose;
static DanceCue  s_remote;
static uint32_t  s_remote_ms = 0;  // when it came, millis()
static bool      s_has_remote = false;

// --- Clock of the designs ----------------------------------------------------
// Runs with s_speed from one frame to the next. The right eye follows the left one.
static uint32_t s_real = 0, s_fx = 0;  // the same moment on both clocks
static float    s_speed = 1;
static float    s_error = 0;           // ms that the left eye is ahead of us
static float    s_extra = 0;           // part of s_speed that makes up for it

static uint32_t clock_at(uint32_t now) {
  const int32_t passed = (int32_t)(now - s_real);
  // The shared clock was set: the designs jump along with it.
  if (s_speed == 1 || passed < 0 || passed > 2000) return s_fx + (uint32_t)passed;
  return s_fx + (uint32_t)(passed * s_speed);
}

uint32_t stage_clock_ms(void) { return clock_at(eye_sync_clock_ms()); }

[[maybe_unused]] static void clock_tick(uint32_t now, float speed) {
  const int32_t passed = (int32_t)(now - s_real);
  s_fx   = clock_at(now);
  s_real = now;
  // Catches up gently, without ever going backwards.
  if (passed > 0 && passed < 500) s_error -= s_extra * passed;
  if (fabsf(s_error) < 2) s_error = 0;
  s_speed = max(0.05f, speed + constrain(s_error / 400, -0.5f, 0.5f));
  s_extra = s_speed - speed;
}

// --- Music -------------------------------------------------------------------

DanceCue stage_cue(uint32_t* ahead) {
  static MusicState m;  // large, only one core comes here
  music_get(&m);
  const uint32_t clock = eye_sync_clock_ms(), offset = clock - millis();
  static float   period = 480;
  if (m.beat.bpm > 0) period = 60000 / m.beat.bpm;  // in a break the tempo may be lost
  DanceCue cue   = {};
  cue.playing    = !m.error && m.song.count > 0 && !m.song.silent;
  cue.known      = m.song.count_known;
  cue.gone       = m.song.gone;
  cue.count      = (uint8_t)m.song.count;
  cue.phrase     = (uint8_t)m.phrases;
  cue.gone_beats = (uint8_t)min(255, m.song.gone_beats);
  cue.period_ms  = period;
  cue.beat_ms    = m.count_ms + offset;
  if (m.back_ms && millis() - m.back_ms < kDropMs) {
    cue.drop_ms = m.back_ms + offset;
    cue.drop    = (uint8_t)constrain(m.back_after, 0, 255);
  }
  *ahead = clock_at(clock) - clock;
  return cue;
}

void stage_receive(const DanceCue& cue, uint32_t ahead) {
  s_remote     = cue;
  s_remote_ms  = millis();
  s_has_remote = true;
  const uint32_t now   = eye_sync_clock_ms();
  const int32_t  error = (int32_t)(now + ahead - clock_at(now));
  if (abs(error) > 1500) {  // just started, or the left eye has
    s_fx    = now + ahead;
    s_real  = now;
    s_error = 0;
  } else {
    // A message is up to a frame old, so single ones are a little wrong while the speed changes.
    s_error = abs(error) < 8 ? 0 : error * 0.5f;
  }
}

// --- What is drawn over the lines --------------------------------------------
static struct {
  bool    on, keep_black;
  float   lids;
  uint8_t dark, flash;     // light: 0 .. 32
  uint8_t glow[256];       // part of white, 0 .. 32, by the square of the radius; 128 = edge
} s_draw;

static bool photo_eye(const EyeRuntime* eye) { return !eye->fx || eye->fx == FX_GLITCH_ALMOND; }

[[maybe_unused]] static void prepare_lines(const EyeRuntime* eye) {
  s_draw.keep_black = photo_eye(eye);  // pupil and the frame around the lids stay black
  s_draw.lids  = eye->fx ? s_pose.lids : 1;  // the photorealistic ones have lids of their own
  s_draw.dark  = (uint8_t)lroundf(32 * constrain(s_pose.light, 0.0f, 1.0f));
  s_draw.flash = s_pose.flash > 0.02f;
  s_draw.on    = s_draw.flash || s_draw.dark < 32 || s_draw.lids < 0.995f;
  if (!s_draw.flash) return;
  for (int i = 0; i < 256; i++) {
    const float r = sqrtf(i / 128.0f), off = (r - s_pose.wave) / 0.16f;
    const float ring = s_pose.wave < 1.3f ? 0.5f * expf(-off * off) : 0;
    const float light = s_pose.flash * (0.85f - 0.35f * r) + ring * min(1.0f, 2 * s_pose.flash);
    s_draw.glow[i] = (uint8_t)(32 * constrain(light, 0.0f, 0.95f));
  }
}

#if MUSIC_DANCE
static constexpr uint32_t kCueLostMs = 1500;  // without news the right eye listens for itself
static constexpr uint32_t kAwakeMs   = 6000;  // after a touch
static constexpr uint32_t kLeadMs    = 25;    // a picture is on its way to the display so long

// Faster than this, these would flash more than three times per second. Checked for all eyes by
// make -C sim check-dance.
static float top_speed(uint8_t fx) {
  switch (fx) {
    case FX_STORM:            // lightning
    case FX_TUNNEL:           // two frames per second fly past
      return 1;
    case FX_HYPNO:
    case FX_LASER:
    case FX_KALEIDO:
    case FX_PLASMA:
      return 1.4f;
    default:
      return 4;
  }
}
#endif

void stage_tick(const EyeRuntime* eye) {
#if MUSIC_DANCE
  static const DancePose k_still;
  static Dance           s_dance;
  const uint32_t         now = eye_sync_clock_ms();
  DanceCue               cue;
  if (g_eye_side == EYE_SIDE_RIGHT && s_has_remote && millis() - s_remote_ms < kCueLostMs) {
    cue = s_remote;
  } else {
    uint32_t unused;
    cue     = stage_cue(&unused);
    s_error = 0;
  }
  const uint32_t touched = eye_gallery_touch_ms();
  const DancePose& pose = s_dance.update(now + kLeadMs, cue, touched && millis() - touched < kAwakeMs);
  const float speed = min(top_speed(eye->fx), pose.speed);
  clock_tick(now, eye->fx == FX_MUSIC ? 1 : speed);
  s_pose = eye->fx == FX_MUSIC ? k_still : pose;
  s_pose.speed = eye->fx == FX_MUSIC ? 1 : speed;
  prepare_lines(eye);
#else
  (void)eye;
#endif
}

const DancePose& stage_pose(void) { return s_pose; }

static inline uint16_t dim(uint32_t p, uint32_t light) {
  return (uint16_t)((((p & 0xF81F) * light >> 5) & 0xF81F) | (((p & 0x07E0) * light >> 5) & 0x07E0));
}

void stage_line(bool, uint32_t index, uint16_t* line, uint32_t n) {
  if (!s_draw.on) return;
  // Distance from the middle, in half pixels. The lids form a lens that closes to a slit;
  // columns and rows need the two directions the other way round.
  const int32_t across = 2 * (int32_t)index - (int32_t)(n - 1);
  int32_t from = 0, to = n;
  if (s_draw.lids < 0.995f) {
    const float rest = 1 - (float)across * across / (n * n);
#if DISPLAY_ROTATE_CCW90
    const int32_t half = (int32_t)(s_draw.lids * sqrtf(max(0.0f, rest)) * n / 2);
#else
    const float   up   = across / (s_draw.lids * n);
    const int32_t half = rest <= 0 || up * up >= 1 ? 0 : (int32_t)(sqrtf(1 - up * up) * n / 2);
#endif
    from = max((int32_t)0, (int32_t)n / 2 - half);
    to   = min((int32_t)n, (int32_t)(n + 1) / 2 + half);
    if (half == 0) to = from;
    memset(line, 0, from * sizeof(*line));
    memset(line + to, 0, (n - to) * sizeof(*line));
  }
  const uint32_t dark = s_draw.dark;
  if (dark < 32) {
    for (int32_t i = from; i < to; i++) line[i] = dim(line[i], dark);
  }
  if (!s_draw.flash) return;
  const uint32_t scale = (128u << 16) / (n * n), across2 = (uint32_t)(across * across);
  for (int32_t i = from; i < to; i++) {
    const uint32_t p = line[i];
    if (!p && s_draw.keep_black) continue;
    const int32_t  along = 2 * i - (int32_t)(n - 1);
    const uint32_t ring  = (across2 + (uint32_t)(along * along)) * scale >> 16;
    const uint32_t white = s_draw.glow[ring > 255 ? 255 : ring];
    if (white) line[i] = (uint16_t)(dim(p, 32 - white) + dim(0xFFFF, white));
  }
}
