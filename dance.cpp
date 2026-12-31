// dance.cpp -- see dance.h.

#include "dance.h"

#include <math.h>
#include <stdlib.h>

static const float PI2 = 6.2831853f;

static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float smooth(float lo, float hi, float v) {
  v = clamp((v - lo) / (hi - lo), 0, 1);
  return v * v * (3 - 2 * v);
}
// Moves value towards target; after `seconds` about two thirds of the way are done.
static void glide(float& value, float target, float dt, float seconds) {
  value += (target - value) * (1 - expf(-dt / seconds));
}

// Where the eyes look on each beat of a phrase. Mostly they hold one place for a whole bar;
// bars 4 and 8 have four steps. Every second phrase is mirrored.
struct Look { float x, y; };
static const Look k_figure[8][4] = {
    {{-.65f, 0}, {-.65f, 0}, {-.65f, 0}, {-.65f, 0}},
    {{.65f, 0}, {.65f, 0}, {.65f, 0}, {.65f, 0}},
    {{-.5f, .5f}, {-.5f, .5f}, {-.5f, .5f}, {-.5f, .5f}},
    {{-.65f, 0}, {0, .6f}, {.65f, 0}, {0, -.4f}},  // once around
    {{.65f, 0}, {.65f, 0}, {.65f, 0}, {.65f, 0}},
    {{-.65f, 0}, {-.65f, 0}, {-.65f, 0}, {-.65f, 0}},
    {{.5f, .5f}, {.5f, .5f}, {.5f, .5f}, {.5f, .5f}},
    {{-.6f, 0}, {.6f, 0}, {0, 0}, {0, -.2f}},      // left, right, middle, closes the eyes
};

static Look look_at(int beat, bool known, int phrase) {
  beat = (beat % 32 + 32) % 32;
  // Without the 1 of the phrase only from side to side, bar by bar.
  Look look = k_figure[known ? beat / 4 : beat / 4 % 2][beat % 4];
  if (known && (phrase & 1)) look.x = -look.x;
  return look;
}

uint32_t dance_song_ms(const DanceCue& cue, uint32_t t) {
  const float beats = clamp((int32_t)(t - cue.beat_ms) / clamp(cue.period_ms, 300, 1000), 0, 4);
  return (cue.phrase * SONG_PHRASE_MS + (cue.count - 1) * SONG_BEAT_MS + (uint32_t)lroundf(beats * SONG_BEAT_MS)) %
         SONG_WRAP_MS;
}

// Rather hurries than waits: at most a quarter of a phrase back, three quarters ahead.
static constexpr int32_t kWaitMs = SONG_PHRASE_MS / 4, kHurryMs = SONG_PHRASE_MS - kWaitMs;

uint8_t dance_phrase(const DanceCue& cue, uint32_t t, uint32_t song) {
  DanceCue first = cue;
  first.phrase   = 0;
  return (uint8_t)((song % SONG_WRAP_MS + SONG_WRAP_MS - dance_song_ms(first, t) + kHurryMs) / SONG_PHRASE_MS);
}

// The musical time runs with the tempo. When it is not where the music is, because a break has slowed
// it down or the 1 turned out to be somewhere else, it hurries or waits: the events follow each
// other faster or slower for some seconds, but nothing jumps.
void Dance::follow_song(uint32_t t, const DanceCue& cue, uint32_t passed) {
  const uint32_t target = cue.count ? dance_song_ms(cue, t) : t % SONG_WRAP_MS;
  if (!started_) {
    pose_.song = target;
    return;
  }
  const float tempo = cue.count ? SONG_BEAT_MS / clamp(cue.period_ms, 300, 1000) : 1;
  const float way   = passed * tempo * (1 - 0.75f * pose_.calm) + song_part_;
  pose_.song += (uint32_t)way;
  song_part_ = way - (uint32_t)way;

  int32_t error = (int32_t)((target + SONG_WRAP_MS - pose_.song % SONG_WRAP_MS) % SONG_WRAP_MS);
  if (error > (int32_t)SONG_WRAP_MS / 2) error -= SONG_WRAP_MS;
  // Whole phrases are only made up by a jump, when this board has just started or lost the other one.
  static constexpr int32_t kSpare = SONG_PHRASE_MS / 4;
  if (error < -kWaitMs - kSpare || error > kHurryMs + kSpare) {
    const int32_t phrases = (int32_t)floorf((error + kWaitMs) / (float)SONG_PHRASE_MS);
    pose_.song += phrases * SONG_PHRASE_MS;
    error -= phrases * (int32_t)SONG_PHRASE_MS;
  }
  // Not while calm: the eyes are to fall asleep, and at the drop it catches up in a rush.
  const float awake = 1 - smooth(0.05f, 0.3f, pose_.calm);
  const float extra = clamp(error / 250.0f, -0.6f * tempo, 2) * awake * passed;
  const float sum   = extra + song_part_, whole = floorf(sum);
  pose_.song += (int32_t)whole;
  song_part_ = sum - whole;
}

DanceCue dance_demo(uint32_t t) {
  static constexpr uint32_t kBeatMs = 475;                 // 126 BPM
  static constexpr uint32_t kLoop = 32, kBreakFrom = 20;   // beats; the drop is at 0
  const uint32_t beat = t / kBeatMs, in = beat % kLoop;
  DanceCue cue   = {};
  cue.playing    = cue.known = true;
  cue.gone       = in >= kBreakFrom;
  cue.count      = (uint8_t)(in + 1);
  cue.phrase     = (uint8_t)(beat / kLoop);
  cue.gone_beats = cue.gone ? (uint8_t)(32 + in - kBreakFrom) : 0;  // a full break at once
  cue.period_ms  = kBeatMs;
  cue.beat_ms    = beat * kBeatMs;
  if (!cue.gone) {
    cue.drop_ms = (beat - in) * kBeatMs;
    cue.drop    = 32;
  }
  return cue;
}

float Dance::force_of(int beats) {
  if (beats < FILL_BEATS) return 0;
  if (beats >= DROP_BEATS) return 1;
  return 0.2f + 0.6f * (beats - FILL_BEATS) / (DROP_BEATS - 1 - FILL_BEATS);
}

const DancePose& Dance::update(uint32_t t, const DanceCue& cue, bool awake) {
  // The clock may jump when the boards find each other.
  const int32_t passed = (int32_t)(t - t_);
  const bool    set    = passed < 0 || passed > 1000;
  const float   dt     = !started_ || set ? 0.03f : passed / 1000.0f;
  follow_song(t, cue, set ? 30 : passed);
  t_ = t;

  // --- Drop, or a small one after a short gap
  push_age_ += dt;
  // Both boards hear the same one at slightly different times; that is no second drop.
  if (cue.drop && (!dropped_ || abs((int32_t)(cue.drop_ms - drop_ms_)) > 2000)) {
    const int32_t age = (int32_t)(t - cue.drop_ms);
    const bool    late = age > 1500;  // heard of it too late
    dropped_  = true;
    drop_ms_  = cue.drop_ms;
    // A little for a fill, a lot after a break.
    const float force = late ? 0 : force_of(cue.drop);
    strength_ = force * (0.75f + 0.25f * smooth(16, 32, cue.drop));
    drop_age_ = age > 0 ? age / 1000.0f : 0;
    // The designs are still busy with the last one for some seconds. Only a real drop cuts in.
    if (force >= 1 || (force > 0 && push_age_ * 1000 >= FLASH_PAUSE_MS)) {
      force_    = force;
      push_age_ = drop_age_;
      lit_      = !flashed_ || t - flash_ms_ >= FLASH_PAUSE_MS;
      if (lit_) {
        flashed_  = true;
        flash_ms_ = t;
        light_    = strength_;
      }
    }
  } else {
    if (!cue.drop) dropped_ = false;
    drop_age_ += dt;
  }
  started_ = true;

  // --- Where in the music
  const float period = clamp(cue.period_ms, 300, 1000);
  float       pos    = 0;  // in beats, 0 .. 32
  if (cue.playing) {
    pos = cue.count - 1 + (int32_t)(t - cue.beat_ms) / period;
    pos -= 32 * floorf(pos / 32);
  }
  const int   beat  = (int)pos;
  const float phase = pos - beat;
  const float bar   = fmodf(pos, 4);
  const float gone  = cue.playing && cue.gone ? cue.gone_beats + clamp((int32_t)(t - cue.beat_ms) / period, 0, 1) : 0;

  // --- Calm and sleepy. The pulse stops as soon as the kick is known to be missing.
  const bool  back      = drop_age_ < 1 && !cue.gone;
  const float calm_to   = awake ? 0 : smooth(2, 12, gone);
  const float sleepy_to  = awake ? 0 : smooth(SLEEPY_BEATS - 1, SLEEPY_BEATS + 4, gone);
  const float wake_s    = back ? 0.2f - 0.15f * (strength_ > 0 ? force_of(cue.drop) : 0) : 1.0f;
  glide(calm_, calm_to, dt, calm_to > calm_ ? 0.5f : wake_s);
  glide(sleepy_, sleepy_to, dt, sleepy_to > sleepy_ ? 0.4f : wake_s);
  const bool on = cue.playing && !cue.gone;
  glide(groove_, on ? 1 : 0, dt, on && back ? 0.1f : on ? 0.8f : 0.3f);

  // --- Pulse. Rises within 50 ms, so that it does not jerk.
  const float rise   = 0.05f * 1000 / period;
  const float onbeat = smooth(0, rise, phase) * expf(-4 * phase);
  const float onbar  = smooth(0, rise, bar) * expf(-1.6f * bar);
  // For eight beats after the drop everything is stronger.
  const float after = strength_ * (1 - smooth(0, 8, drop_age_ * 1000 / period));
  const float pulse = groove_ * (1 + 1.5f * after);

  // --- Gaze: gets there exactly on the beat
  const Look  from = look_at(beat, cue.known, cue.phrase);
  const Look  to   = look_at(beat + 1, cue.known, cue.phrase + (beat == 31));
  const float way  = smooth(0.65f, 1, phase);
  const float sway = 0.05f * sinf(PI2 / 4 * pos);
  const float hold = force_ * (1 - smooth(1.2f, 2, push_age_));  // stares at the drop
  const float x    = (from.x + (to.x - from.x) * way + sway) * groove_ * (1 - hold);
  const float y    = (from.y + (to.y - from.y) * way) * groove_ * (1 - hold);
  glide(pose_.x, x, dt, on ? 0.04f : 0.4f);
  glide(pose_.y, y, dt, on ? 0.04f : 0.4f);
  pose_.droop = 0.35f * calm_;
  glide(pose_.follow, cue.playing ? 1 : 0, dt, 0.8f);

  // --- Pupil, lids, light
  const float wide  = force_ * (1 - smooth(1, 3, push_age_));
  const float pupil = 0.4f + pulse * (0.07f * onbeat + 0.28f * onbar) - 0.2f * calm_ + 0.6f * wide;
  glide(pose_.pupil, clamp(pupil, 0, 1), dt, 0.03f);
  // Closes the eyes for the last beat of a phrase and opens them on the 1.
  const float shut = cue.known && on ? smooth(31.35f, 31.6f, pos) * (1 - smooth(31.75f, 31.98f, pos)) : 0;
  const float breath = 0.5f + 0.5f * sinf(PI2 * (t % 4500) / 4500);
  pose_.blink = 1 - smooth(0.7f, 1, groove_) * shut;
  pose_.lids  = 1 - 0.15f * calm_ - (0.23f - 0.06f * breath) * sleepy_;
  // Some designs blink on their own clock, which is slow now: they would stay shut for seconds.
  pose_.may_blink = calm_ < 0.2f && !(force_ > 0 && push_age_ < 1.5f);
  pose_.calm = 0.45f * calm_ + 0.55f * sleepy_;

  pose_.count  = cue.playing ? pos : -1;
  pose_.groove = groove_;

  // --- Movement
  const float punch = strength_ * smooth(0, 0.06f, drop_age_) * expf(-drop_age_ / 0.45f);
  pose_.zoom  = 1 + pulse * (0.010f * onbeat + 0.025f * onbar) + 0.35f * punch;
  pose_.swing = 1 + 0.35f * groove_ * onbar;
  pose_.rush  = 1.8f * strength_ * expf(-drop_age_ / 1.2f);
  pose_.drop_s = force_ > 0 ? push_age_ : 1e9f;
  pose_.force  = force_;

  // --- Lights up once
  pose_.flash = 0;
  if (lit_) {
    const float age = (int32_t)(t - flash_ms_) / 1000.0f;
    pose_.flash = light_ * smooth(0, 0.05f, age) * expf(-age / 0.4f) * (1 - smooth(0.6f, 1.1f, age));
    if (age > 2 || age < 0) lit_ = false;
  }

  // Back to exactly nothing without music.
  if (!cue.playing && pose_.follow < 0.01f && groove_ < 0.01f && calm_ < 0.01f && sleepy_ < 0.01f &&
      drop_age_ > 8) {
    groove_ = calm_ = sleepy_ = strength_ = force_ = 0;
    const uint32_t song = pose_.song;
    pose_      = DancePose();
    pose_.song = song;
  }
  return pose_;
}
