#include "stage.h"

#include <Arduino.h>

#include "config.h"
#include "eye_gallery.h"
#include "eye_runtime.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "fx_eyes.h"
#include "music.h"
#include "settings.h"

// The Arduino core builds with -Os; the pixel loops need speed.
#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

static constexpr uint32_t kDropMs    = 10000; // so long a drop is passed on

static DancePose s_pose;
static DanceCue  s_heard;          // for this frame, see stage_heard()
static DanceCue  s_remote;
static MusicState s_music;         // large, only one core uses it
static float     s_levels[BAND_COUNT];
static uint32_t  s_remote_ms = 0;  // when it came, millis()
static bool      s_has_remote = false;
static uint32_t  s_song = 0, s_song_t = 0;  // DancePose::song, and when it was so on the shared clock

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
  const MusicState& m = s_music;
  music_get(&s_music);
  const uint32_t clock = eye_sync_clock_ms(), offset = clock - millis();
  static float   period = 480;
  if (m.beat.bpm > 0) period = 60000 / m.beat.bpm;  // in a break the tempo may be lost
  DanceCue cue   = {};
  cue.playing    = !m.error && m.song.count > 0 && !m.song.silent;
  cue.known      = m.song.count_known;
  cue.gone       = m.song.gone;
  cue.count      = (uint8_t)m.song.count;
  cue.gone_beats = (uint8_t)min(255, m.song.gone_beats);
  cue.period_ms  = period;
  cue.beat_ms    = m.count_ms + offset;
  if (m.back_ms && millis() - m.back_ms < kDropMs) {
    cue.drop_ms = m.back_ms + offset;
    cue.drop    = (uint8_t)constrain(m.back_after, 0, 255);
  }
  if (cue.playing) {
    cue.phrase = dance_phrase(cue, s_song_t, s_song);
  } else {  // the musical time simply goes on
    cue.count     = (uint8_t)(s_song % SONG_PHRASE_MS / SONG_BEAT_MS + 1);
    cue.phrase    = (uint8_t)(s_song / SONG_PHRASE_MS);
    cue.period_ms = SONG_BEAT_MS;
    cue.beat_ms   = s_song_t - s_song % SONG_BEAT_MS;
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

// --- What changes on the finished lines ---------------------------------------
static struct {
  bool    on;
  float   lids;
  int32_t gain;  // * 256
  bool    white; // the whole picture, for the strobe
} s_draw;

// These show an eye. Only they get lids and look sleepy.
static bool real_eye(uint8_t fx) { return fx == FX_NONE || fx == FX_GLITCH_ALMOND || fx == FX_DRAGON; }

// These light up at a drop in a way of their own (FxFrame::hit).
static bool own_light(uint8_t fx) {
  return fx == FX_DISCO || fx == FX_TUNNEL || fx == FX_HYPNO || fx == FX_KALEIDO || fx == FX_ACID ||
         fx == FX_STICKER || fx == FX_DISCO_GRIN || fx == FX_CAT_TUNNEL ||
         fx == FX_PLASMA || fx == FX_STORM || fx == FX_SYMBOLS || fx == FX_NONE ||
         (fx >= FX_EQUALIZER && fx <= FX_SCOPE);
}

// These get a strobe at a real drop, not at a small one: the whole display flashes white. It is the only thing that flashes
// more than three times per second, on purpose, see the warning in README.md. So it lasts only as
// long as the light of a drop, about a second, and like that comes at most every 5 s.
static constexpr float kStrobeS = 0.1f;  // ten flashes per second
static bool has_strobe(uint8_t fx) { return fx == FX_STICKER || fx == FX_STICKER_BLACK; }

[[maybe_unused]] static void prepare_lines(const EyeRuntime* eye) {
  const bool  real  = real_eye(eye->fx);
  const float dark  = eye->fx == FX_DISCO ? 0 : real ? 0.22f : 0.5f;  // the ball goes dark by itself
  const bool  own   = own_light(eye->fx);
  const float flash = own ? 0 : s_pose.flash;
  const float calm  = s_pose.calm * (own ? 1 - s_pose.flash : 1);  // their light starts at once
  s_draw.lids = eye->fx && real ? s_pose.lids : 1;  // the photorealistic ones have lids of their own
  s_draw.gain = (int32_t)lroundf(256 * (1 - dark * calm + 2.0f * flash));
  s_draw.on   = abs(s_draw.gain - 256) > 3 || s_draw.lids < 0.995f;
  s_draw.white = has_strobe(eye->fx) && s_pose.force >= 1 && s_pose.flash > 0 && fmodf(s_pose.drop_s, kStrobeS) < kStrobeS / 2;
}

#if MUSIC_DANCE
// They rise at once and fall slowly. The demo makes them up, a kick and some highs.
static void levels_tick(const DanceCue& cue, uint32_t now, bool demo) {
  static uint32_t before = 0;
  const float fall = expf(-(float)constrain((int32_t)(now - before), 0, 500) / 140);
  before = now;
  const float phase = constrain((int32_t)(now - cue.beat_ms) / max(cue.period_ms, 1.0f), 0.0f, 1.0f);
  const float kick  = cue.gone ? 0 : expf(-5 * phase), hat = expf(-6 * fabsf(phase - 0.5f));
  const float made[BAND_COUNT] = {kick, 0.3f + 0.4f * kick, 0.45f, 0.2f + 0.6f * hat};
  for (int i = 0; i < BAND_COUNT; i++) {
    const float level = !cue.playing ? 0 : demo ? made[i] : s_music.beat.level[i];
    s_levels[i] = max(level, s_levels[i] * fall);
  }
}

static constexpr uint32_t kCueLostMs = 1500;  // without news the right eye listens for itself
static constexpr uint32_t kAwakeMs   = 6000;  // after a touch
static constexpr uint32_t kLeadMs    = 25;    // a picture is on its way to the display so long

// Faster than this, some would flash more than three times per second. Checked for all by
// make -C sim check-dance.
static float speed_of(uint8_t fx, const DancePose& pose) {
  switch (fx) {
    case FX_NONE:
    case FX_MUSIC:
      return 1;
    case FX_DISCO:            // nearly stop, and get a push at the drop
    case FX_VINYL:
      return pose.speed(0.06f, 1.2f);
    case FX_LASER:            // these get a push too
      return pose.speed(0.3f, 1.2f);
    case FX_STICKER:
    case FX_STICKER_BLACK:
      return pose.speed(0.3f, pose.drop_s < 2 ? 0.4f : 1) * (1 - 0.12f * pose.follow);
    case FX_STORM:            // lightning
      return pose.speed(0.3f, 1);
    case FX_DISCO_GRIN:
      return pose.speed(0.3f, pose.drop_s < 3 ? 0.5f : 1);
    case FX_CAT_TUNNEL:       // these have a rush of their own
    case FX_TUNNEL:           // two frames per second fly past
      return pose.speed(0.3f, 1);
    case FX_VORTEX:           // two pairs of tiles per second fly past
      return pose.speed(0.3f, 1.1f);
    case FX_HORIZON:
    case FX_HYPNO:
    case FX_KALEIDO:
    case FX_PLASMA:
    case FX_DMT:
      return pose.speed(0.3f, 1.4f);
    case FX_ACID:             // is stirred at the drop
      return pose.speed(0.3f, 2);
    case FX_CHROME:           // bursts at the drop
      return pose.speed(0.3f, 2.5f);
    default:
      return pose.speed(0.3f, 4);
  }
}

// The clock of the designs goes with the tempo: SONG_BEAT_MS per beat. Also keeps it in step with
// the bar: everything that repeats after 500, 1000 or 2000 ms is on the beat, and what takes several
// bars begins with one. It does not know which, so that it never has far to go. Rather waits than
// hurries, because of the flash limit.
static float with_music(float speed, const DanceCue& cue, const DancePose& pose, uint32_t now) {
  if (!cue.playing) return speed;
  speed += min(speed, 1.0f) * (SONG_BEAT_MS / constrain(cue.period_ms, 300.0f, 1000.0f) - 1);
  if (cue.gone || pose.calm > 0.15f || pose.rush > 0.3f) return speed;  // not now
  static constexpr int32_t kSpan = SONG_BAR_MS;
  int32_t error = (int32_t)((dance_song_ms(cue, now + kLeadMs) + kSpan - clock_at(now) % kSpan) % kSpan);
  if (error > kSpan * 3 / 10) error -= kSpan;
  return speed + constrain(error / 300.0f, -0.6f, 0.25f);
}
#endif

void stage_tick(const EyeRuntime* eye) {
#if MUSIC_DANCE
  static const DancePose k_still;
  static Dance           s_dance;
  const uint32_t         now = eye_sync_clock_ms();
  uint32_t               unused;
  DanceCue               cue = stage_cue(&unused);
  if (g_eye_side == EYE_SIDE_RIGHT && s_has_remote && millis() - s_remote_ms < kCueLostMs) {
    cue = s_remote;
  } else {
    s_error = 0;
  }
  if (settings().dance == DANCE_DEMO) cue = dance_demo(now + kLeadMs);
  s_heard = cue;
  if (settings().dance == DANCE_OFF) cue = {};  // as if there was no music; the musical time is the clock
  levels_tick(cue, now, settings().dance == DANCE_DEMO);
  const uint32_t touched = eye_gallery_touch_ms();
  const DancePose& pose = s_dance.update(now + kLeadMs, cue, touched && millis() - touched < kAwakeMs);
  s_song   = pose.song;
  s_song_t = now + kLeadMs;
  clock_tick(now, with_music(speed_of(eye->fx, pose), cue, pose, now));
  s_pose = eye->fx == FX_MUSIC ? k_still : pose;
  prepare_lines(eye);
#else
  (void)eye;
#endif
}

const DancePose& stage_pose(void) { return s_pose; }
uint32_t stage_song_ms(void) {
#if MUSIC_DANCE
  return s_song;
#else
  return eye_sync_clock_ms();
#endif
}
const DanceCue&  stage_heard(void) { return s_heard; }
const float*     stage_levels(void) { return s_levels; }

bool stage_real_eye(uint8_t fx) { return real_eye(fx); }

void stage_line(bool, uint32_t index, uint16_t* line, uint32_t n) {
  if (s_draw.white) {
    memset(line, 0xFF, n * sizeof(*line));
    return;
  }
  if (!s_draw.on) return;
  int32_t from = 0, to = n;
  if (s_draw.lids < 0.995f) {
    // The lids form a lens; columns and rows need the two directions the other way round.
    const int32_t across = 2 * (int32_t)index - (int32_t)(n - 1);  // from the middle, half pixels
#if DISPLAY_ROTATE_CCW90
    const float   rest = 1 - (float)across * across / (n * n);
    const int32_t half = (int32_t)(s_draw.lids * sqrtf(max(0.0f, rest)) * n / 2);
#else
    const float   up   = across / (s_draw.lids * n);
    const int32_t half = up * up >= 1 ? 0 : (int32_t)(sqrtf(1 - up * up) * n / 2);
#endif
    from = max((int32_t)0, (int32_t)n / 2 - half);
    to   = min((int32_t)n, (int32_t)(n + 1) / 2 + half);
    if (half == 0) to = from;
    memset(line, 0, from * sizeof(*line));
    memset(line + to, 0, (n - to) * sizeof(*line));
  }
  const int32_t gain = s_draw.gain;
  if (gain < 256) {
    const uint32_t light = gain >> 3;
    for (int32_t i = from; i < to; i++) {
      const uint32_t p = line[i];
      line[i] = (uint16_t)((((p & 0xF81F) * light >> 5) & 0xF81F) | (((p & 0x07E0) * light >> 5) & 0x07E0));
    }
  } else if (gain > 256) {
    // Every color gets brighter; what no longer fits into it makes it whiter. Black stays black.
    for (int32_t i = from; i < to; i++) {
      const uint32_t p = line[i];
      if (!p) continue;
      int32_t r = (int32_t)(p >> 11) * gain >> 8, g = (int32_t)(p >> 5 & 63) * gain >> 8, b = (int32_t)(p & 31) * gain >> 8;
      const int32_t over = (r > 31 ? r - 31 : 0) + (g > 63 ? (g - 63) >> 1 : 0) + (b > 31 ? b - 31 : 0);
      r += over >> 3;
      g += over >> 2;
      b += over >> 3;
      line[i] = (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b));
    }
  }
}
