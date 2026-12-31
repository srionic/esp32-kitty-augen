// song_structure.cpp -- see song_structure.h.

#include "song_structure.h"

#include <math.h>
#include <string.h>

// A beat is judged this far after it: the kick has built up by then.
static const float JUDGE_AT   = 0.35f;
static const float FREE_RUN_S = 90;       // count on this long without a kick
static const int   SILENT_BEATS = 8;     // then the music is off
static const int   BEFORE = 4;           // beats to compare the volume with
static const int   RECHECK = 16;         // beats into a gap in which it may still turn out to be the volume
static const int   FADE   = 8;           // the same so many beats earlier, if it was turned down slowly
static const int   PATIENCE   = 8;        // beats before a new tempo or place is believed

static float amplitude(float db) { return powf(10.0f, db / 20); }

void SongStructure::reset() {
  memset(power_, 0, sizeof(power_));
  memset(low_, 0, sizeof(low_));
  memset(rise_, 0, sizeof(rise_));
  memset(shape_, 0, sizeof(shape_));
  memset(levels_, 0, sizeof(levels_));
  memset(kicks_, 0, sizeof(kicks_));
  memset(db_, 0, sizeof(db_));
  memset(places_, 0, sizeof(places_));
  memset(&out_, 0, sizeof(out_));
  hops_ = 0;
  period_ = clock_ = usual_ = likeness_ = loud_db_ = 0;
  other_tempo_ = other_place_ = 0;
  judged_ = true;
  beat_ = gone_since_ = -1;
  gone_ = back_ = played_ = one_ = silent_ = 0;
  kick_count_ = 0;
  was_known_ = false;
  move_wait_ = 0;
}

const SongOutput &SongStructure::process(const BeatOutput &in) {
  out_.beat = out_.gone_start = out_.back = out_.stopped = false;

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
    if (out_.gone) out_.gone_beats++;
    // Silence, or something without a beat for a long time.
    if (gone_ * period_ > FREE_RUN_S * BEAT_HOPS_PER_S) reset();
  }
  if (!judged_ && clock_ >= JUDGE_AT) {
    judged_ = true;
    judge_beat();
    judge_change();
  }
  if (!out_.gone && !out_.back) out_.gone_beats = 0;
  out_.depth = fminf(1, out_.gone_beats / tuning.full_depth);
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
    kick_count_ = 0;                       // learned at the wrong place
    memset(shape_, 0, sizeof(shape_));
  }
}

// --- Kick there or not --------------------------------------------------------
void SongStructure::judge_beat() {
  // The last whole beat as a row of loudness in the bass, without its mean: the shape of the
  // hit. Then: how much of the usual shape is in it? A held or an off-beat bass has the
  // energy but not the shape, a quiet kick has the shape.
  const int whole = (int)period_;
  float shape[SHAPE], mean = 0;
  for (int k = 0; k < SHAPE; k++) {
    const int from = whole * k / SHAPE, to = whole * (k + 1) / SHAPE;
    float power = 0;
    for (int i = from; i < to; i++) power += power_[(hops_ - 1 - whole + 1 + i) % HOPS][BAND_LOW];
    shape[k] = sqrtf(power / (to - from));
    mean += shape[k] / SHAPE;
  }
  float norm = 0, own = 0, level = 0;
  for (float &s : shape) {
    s -= mean;
    own += s * s;
  }
  for (float s : shape_) norm += s * s;
  for (int shift = -1; shift <= 1 && norm > 0; shift++) {     // the clock may be a little off
    float same = 0;
    for (int k = 0; k < SHAPE; k++) same += shape[k] * shape_[(k + shift + SHAPE) % SHAPE];
    level = fmaxf(level, same / norm);
  }
  likeness_ = own > 0 ? level * sqrtf(norm / own) : 0;
  float kick = 0, bass = 0;
  for (int i = 0; i < whole; i++) {
    const int at = (hops_ - 1 - i) % HOPS;
    kick += rise_[at];
    bass += power_[at][BAND_LOW];
  }
  kick = sqrtf(kick * sqrtf(bass / whole));
  // Both compared with the usual kick. shape_ belongs to a kick of strength 1.
  if (norm > 0 && usual_ > 0) {
    level = powf(fminf(level / usual_, 2), tuning.shape_share) *
            powf(kick / usual_, 1 - tuning.shape_share);
  } else {
    level = 1;
  }
  out_.kick_level = level;

  // Music off: far below the usual loudness in all bands. That is no missing kick.
  float loud = 1e-12f;
  for (int i = 0; i < whole; i++) {
    for (int b = 0; b < BAND_COUNT; b++) loud += power_[(hops_ - 1 - i) % HOPS][b] / whole;
  }
  const float loud_db = 10 * log10f(loud);
  if (level > tuning.kick_back) loud_db_ = played_ ? loud_db_ + 0.1f * (loud_db - loud_db_) : loud_db;
  out_.silent = played_ && loud_db < loud_db_ - tuning.silent_below;
  silent_ = out_.silent ? silent_ + 1 : 0;
  if (silent_ >= SILENT_BEATS) {      // what comes next has another beat and another 1
    reset();
    out_.silent = out_.stopped = true;
    return;
  }

  // Some tracks have a weaker kick on every second or fourth beat. It is only missing if it is
  // also weaker than at the same place of the last two bars.
  const float same_place = fmaxf(levels_[(beat_ + 4) % 8], levels_[beat_ % 8]);
  const bool  as_always = !out_.gone && level > tuning.as_always * same_place;
  levels_[beat_ % 8] = level;

  if (level < tuning.kick_gone && !as_always) {
    if (gone_ == 0) gone_since_ = beat_;
    gone_++;
    back_ = 0;
  } else if (level > tuning.kick_back) {
    back_++;
    played_++;
    if (!out_.gone) gone_ = 0;
  } else if (!out_.gone) {
    gone_ = 0;
  }
  learn_kick(shape, kick);

  if (!out_.gone) {
    if (played_ >= 16 && gone_ >= tuning.gone_after && !silent_ && back_ == 0) {
      if (turned_down()) return;
      out_.gone = out_.gone_start = true;
      out_.gone_beats = (int)(beat_ - gone_since_) + 1;
    }
    return;
  }
  if (back_ == 0) {
    // At the first look it may have been unclear that only the volume went down.
    if (silent_ || beat_ - gone_since_ > RECHECK || !turned_down()) return;
    out_.gone = false;
    out_.back = true;
    return;
  }
  const long first = beat_ - back_ + 1;               // the first kick after the gap
  const bool on_grid = out_.count_known && ((first - one_) % 8 + 8) % 8 == 0;
  if (back_ < (on_grid || level > tuning.back_strong ? 1 : tuning.back_confirm)) return;
  const int length = (int)(first - gone_since_);
  out_.gone = false;
  gone_ = 0;
  out_.back = true;
  out_.gone_beats = length;
  if (length >= tuning.hint_after) hint(first, tuning.back_weight);
}

// The usual kick is the median of the last ones: single loud hits do not make the others look
// weak. It is nearly kept through a break; a much quieter track is accepted after two minutes.
void SongStructure::learn_kick(const float *shape, float kick) {
  if (gone_ > 0) {
    for (float &k : kicks_) k *= gone_ > 160 ? 0.98f : 0.999f;
  } else if (kick > 0) {
    kicks_[kick_count_++ % KICKS] = kick;
    const float rate = kick_count_ == 1 ? 1 : kick_count_ < 8 ? 0.3f : 0.05f;
    for (int k = 0; k < SHAPE; k++) shape_[k] += rate * (shape[k] / kick - shape_[k]);
  }
  float sorted[KICKS];
  const int n = kick_count_ < KICKS ? kick_count_ : KICKS;
  for (int i = 0; i < n; i++) {
    int at = i;
    for (; at > 0 && sorted[at - 1] > kicks_[i]; at--) sorted[at] = sorted[at - 1];
    sorted[at] = kicks_[i];
  }
  usual_ = n ? sorted[n / 2] : 0;
}

// Somebody turned the volume down: the bands fell by the same amount and the bass still hits in
// the usual way. Without a kick it is mostly the bass that falls. The highs are the first to
// vanish in the noise. The usual values move along, so the kick is there again.
bool SongStructure::turned_down() {
  if (likeness_ < tuning.volume_shape) return false;
  float fall = volume_fall(0);
  if (fall <= 0) fall = volume_fall(FADE);
  if (fall <= 0) return false;
  const float factor = amplitude(-fall);
  for (float &k : kicks_) k *= factor;
  usual_ *= factor;
  for (float &l : levels_) l = 1;
  loud_db_ -= fall;
  gone_ = 0;
  return true;
}

// By how many dB all bands fell compared with the beats so long before the first weak one;
// 0 if they did not fall alike.
float SongStructure::volume_fall(int earlier) const {
  const long from = gone_since_ - earlier;
  if (from < BEFORE) return 0;
  float least = 100, most = -100, sum = 0;
  int   bands = 0;
  for (int b = 0; b < BAND_COUNT; b++) {
    float before = 0, after = 0;
    int   beats = 0;
    for (int i = 1; i <= BEFORE; i++) before += db_[(from - i) % BEATS][b] / BEFORE;
    for (long i = gone_since_; i <= beat_ - 2; i++, beats++) after += db_[i % BEATS][b];
    if (!beats) return 0;
    after /= beats;
    if (b == BAND_HIGH && after < tuning.volume_noise) continue;
    const float fall = before - after;
    least = fminf(least, fall);
    most = fmaxf(most, fall);
    sum += fall;
    bands++;
  }
  return least < tuning.volume_step || most - least > tuning.volume_spread ? 0 : sum / bands;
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
