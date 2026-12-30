// song_structure.cpp -- see song_structure.h.

#include "song_structure.h"

#include <math.h>
#include <string.h>

// A beat is judged this far after it: the kick has built up by then.
static const float JUDGE_AT   = 0.35f;
static const float FREE_RUN_S = 90;       // count on this long without a kick
static const int   PATIENCE   = 8;        // beats before a new tempo or place is believed

static float amplitude(float db) { return powf(10.0f, db / 20); }

void SongStructure::reset() {
  memset(low_, 0, sizeof(low_));
  memset(rise_, 0, sizeof(rise_));
  memset(power_, 0, sizeof(power_));
  memset(kick_, 0, sizeof(kick_));
  memset(db_, 0, sizeof(db_));
  memset(places_, 0, sizeof(places_));
  memset(&out_, 0, sizeof(out_));
  hops_ = 0;
  period_ = clock_ = usual_ = 0;
  other_tempo_ = other_place_ = 0;
  judged_ = true;
  beat_ = gone_since_ = -1;
  gone_ = back_ = played_ = one_ = 0;
  was_known_ = false;
  move_wait_ = 0;
}

const SongOutput &SongStructure::process(const BeatOutput &in) {
  out_.beat = out_.break_start = out_.drop = false;

  memmove(&low_[1], &low_[0], 4 * sizeof(float));
  low_[0] = amplitude(in.level_db[BAND_LOW]);
  const int at = hops_ % HOPS;
  rise_[at] = fmaxf(0, low_[0] - fmaxf(low_[3], low_[4]));
  for (int b = 0; b < BAND_COUNT; b++) {
    const float a = amplitude(in.level_db[b]);
    power_[at][b] = a * a;
  }
  hops_++;

  if (in.locked) follow(in);
  if (period_ <= 0) return out_;
  clock_ += 1 / period_;
  if (clock_ >= 1) {
    clock_ -= 1;
    beat_++;
    judged_ = false;
    out_.beat = true;
    if (out_.in_break) out_.break_beats++;
    // Silence, or something without a beat for a long time.
    if (gone_ * period_ > FREE_RUN_S * BEAT_HOPS_PER_S) reset();
  }
  if (!judged_ && clock_ >= JUDGE_AT) {
    judged_ = true;
    judge_beat();
    judge_change();
  }
  out_.count = beat_ < 0 ? 0 : (int)(((beat_ - one_) % 32 + 32) % 32) + 1;
  return out_;
}

// The clock follows the grid of the BeatDetector only while there are kicks. In a break the
// grid gets pulled to basses and chords; the music comes back in the old time.
void SongStructure::follow(const BeatOutput &in) {
  const float period = 60 * BEAT_HOPS_PER_S / in.bpm;
  if (period_ <= 0) {
    if (!in.beat) return;
    period_ = period;
    clock_ = 1;
    return;
  }
  if (!in.beat || gone_ > 0) return;
  if (fabsf(period - period_) < 0.03f * period_) {
    period_ += 0.1f * (period - period_);
    other_tempo_ = 0;
  } else if (++other_tempo_ >= PATIENCE) {
    period_ = period;
    other_tempo_ = 0;
  }
  const float ahead = clock_ < 0.5f ? clock_ : clock_ - 1;
  if (fabsf(ahead) < 0.15f) {
    clock_ -= 0.25f * ahead;
    other_place_ = 0;
  } else if (++other_place_ >= PATIENCE) {
    clock_ -= ahead;
    other_place_ = 0;
  }
}

// --- Kick there or not -> break and drop -------------------------------------
void SongStructure::judge_beat() {
  const int now = beat_ % BEATS;
  float kick = 0, bass = 0;
  const int whole = (int)period_;
  for (int i = 0; i < whole; i++) {
    const int at = (hops_ - 1 - i) % HOPS;
    kick += rise_[at];
    bass += power_[at][BAND_LOW];
  }
  // Both have to be there: something that hits, and the energy behind it. A held bass note
  // has only the second, a tick in the bass only the first. The whole beat counts, so it
  // does not matter if the grid is a little off.
  kick = sqrtf(kick * sqrtf(bass / whole));
  kick_[now] = kick;

  // The usual strength follows kicks quickly upwards, slowly downwards, and is nearly
  // kept through a break. A much quieter track is accepted after about two minutes.
  if (kick > usual_) usual_ += 0.3f * (kick - usual_);
  else if (kick > tuning.kick_gone * usual_) usual_ += 0.05f * (kick - usual_);
  else usual_ *= gone_ > 160 ? 0.98f : 0.999f;
  const float level = usual_ > 0 ? kick / usual_ : 0;
  out_.kick_level = level;

  if (level < tuning.kick_gone) {
    if (gone_ == 0) gone_since_ = beat_;
    gone_++;
    back_ = 0;
  } else if (level > tuning.kick_back) {
    back_++;
    played_++;
    if (!out_.in_break) gone_ = 0;
  } else if (!out_.in_break) {
    gone_ = 0;
  }

  if (!out_.in_break) {
    // Breaks begin on the 1. A kick that stops in the second half of a phrase is mostly back
    // on the next 1, so wait for that.
    float wait = tuning.break_after;
    if (out_.count_known) {
      const int place = ((gone_since_ - one_) % 32 + 32) % 32;    // 0 = on the 1
      if (place < 5) wait = tuning.break_after_1;
      else if (place >= (int)tuning.fill_from) wait = 32 - place + tuning.break_after_1;
    }
    if (played_ >= 16 && gone_ >= wait) {
      out_.in_break = out_.break_start = true;
      out_.break_beats = (int)(beat_ - gone_since_) + 1;
    }
    return;
  }
  if (back_ == 0) return;
  const long first = beat_ - back_ + 1;               // the first kick after the break
  const bool on_grid = out_.count_known && ((first - one_) % 8 + 8) % 8 == 0;
  if (back_ < (on_grid || level > tuning.drop_strong ? 1 : tuning.drop_confirm)) return;
  const long length = first - gone_since_;
  out_.in_break = false;
  out_.break_beats = 0;
  gone_ = 0;
  if (length >= tuning.drop_min_break) {
    out_.drop = true;
    hint(first, tuning.drop_weight);
  }
}

// --- Where is the 1? ---------------------------------------------------------
// Something came or went: 1, 2, 4 and 8 beats from here on against as many before. A kick
// that returns shows at once, a pad that fades in only over 8 beats.
void SongStructure::judge_change() {
  // The last whole beat, from just before it to just before this one.
  const long last = beat_ - 1;
  if (last < 0) return;
  const int whole = (int)period_, end = (int)((JUDGE_AT + 0.1f) * period_);
  for (int b = 0; b < BAND_COUNT; b++) {
    float power = 0;
    for (int i = end; i < end + whole; i++) power += power_[(hops_ - 1 - i) % HOPS][b];
    db_[last % BEATS][b] = 10 * log10f(power / whole + 1e-12f);
  }
  for (int width = 1; width <= 8; width *= 2) {
    const long at = last - width + 1;
    if (at < width) break;
    float change = 0;
    for (int b = 0; b < BAND_COUNT; b++) {
      float before = 0, after = 0;
      for (int i = 0; i < width; i++) {
        after += db_[(at + i) % BEATS][b];
        before += db_[(at - 1 - i) % BEATS][b];
      }
      change += fminf(fabsf(after - before) / width, tuning.band_max);
    }
    hint(at, fminf(fmaxf(0, change - tuning.change_min), tuning.change_max));
  }
  for (float &p : places_) p *= 1 - 1 / tuning.place_memory;
  place_grid();
}

void SongStructure::hint(long beat, float weight) { places_[(beat % 32 + 32) % 32] += weight; }

void SongStructure::place_grid() {
  int best = one_;
  for (int i = 0; i < 32; i++) {
    if (places_[i] > places_[best]) best = i;
  }
  // The place of the 1 only moves when another one is clearly better. Every sound that comes
  // in is a hint for its own beat; without this the count would start again there each time.
  const float ratio = was_known_ ? tuning.move_ratio_known : tuning.move_ratio;
  const bool better = best != one_ && places_[best] > tuning.move_score &&
                      places_[best] > ratio * places_[one_];
  move_wait_ = better ? move_wait_ + 1 : 0;
  if (better && move_wait_ >= (was_known_ ? tuning.move_after_known : 1)) {
    one_ = best;
    was_known_ = false;
    move_wait_ = 0;
  }
  float other = 0;
  for (int i = 0; i < 32; i++) {
    const int apart = (i - one_ + 32) % 32;
    if (apart > 2 && apart < 30) other = fmaxf(other, places_[i]);
  }
  out_.count_known = places_[one_] > tuning.known_score && places_[one_] > tuning.known_ratio * other;
  if (out_.count_known) was_known_ = true;
}
