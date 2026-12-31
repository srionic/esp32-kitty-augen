// beat_detector.cpp -- see beat_detector.h.
//
// Every hop: energy per band -> onsets (how much louder did it get) -> kick.
// Four times per second, two separate questions:
//   How fast?   Autocorrelation of the onsets in all bands over the last 8 s.
//   Where?      The place in the beat at which the bass sets in, collected over about a
//               minute. Off-beat bass and hi-hats fool any shorter look.

#include "beat_detector.h"

#include <math.h>
#include <string.h>

// --- Tuning ----------------------------------------------------------------
// Band level at 0 dB microphone gain. The microphones themselves are at -107 to -114 in the cat;
// a higher limit cuts off the highs of normal music first, and of quiet music the kick.
static const float SILENCE_DB        = -105.0f;
static const float ONSET_MAX_DB      = 15.0f;   // a jump out of silence counts no more
static const float ONSET_MIN         = 2.5f;    // weaker is never a kick
// Share of the grid's bass onsets that needs a click in the mids at the same time: the
// kick has one, a bass note mostly not. All of it would fail on a muffled microphone.
static const float CLICK_SHARE       = 0.3f;
static const float CLICK_FULL        = 8.0f;    // onset strength of the mids that is enough
static const float PLACE_MEMORY_S    = 60.0f;
static const float MOVE_ADVANTAGE    = 1.15f;   // the grid moves to a place this much better
static const float KICK_RELATIVE     = 0.5f;    // of the strongest onset lately
static const float KICK_GAP_S        = 0.25f;   // 240 BPM, no two kicks closer
static const float KICK_WINDOW       = 0.15f;   // beats before and after the grid
static const int   TEMPO_EVERY       = 32;      // hops
static const int   TEMPO_SLICES      = 24;      // hops that share the work of an update
static const int   TEMPO_MIN_HOPS    = 375;     // 3 s before the first guess
static const float LOCK_CONFIDENCE   = 0.30f;
static const float KEEP_CONFIDENCE   = 0.15f;
static const float CHANGE_ADVANTAGE  = 1.3f;    // a new tempo has to fit this much better
static const int   CHANGE_UPDATES    = 8;       // for 2 s
static const int   KEEP_WEAK_UPDATES = 32;      // about 8 s without a clear beat
// The onset strength peaks this long after the kick starts (filters, averaging).
// Measured with `mic_test.py`, the grid is moved forward by it.
static const float ONSET_DELAY_HOPS  = 4.5f;

static float to_db(float energy) { return 10.0f * log10f(energy + 1e-12f); }
static float amplitude(float db) { return powf(10.0f, db / 20); }

// --- Filters ---------------------------------------------------------------
void BeatDetector::Biquad::lowpass(float hz, float q) {
  const float w = 2 * (float)M_PI * hz / BEAT_SAMPLE_RATE, c = cosf(w);
  const float alpha = sinf(w) / (2 * q), a0 = 1 + alpha;
  b1 = (1 - c) / a0;
  b0 = b2 = b1 / 2;
  a1 = -2 * c / a0;
  a2 = (1 - alpha) / a0;
  z1 = z2 = 0;
}

void BeatDetector::Biquad::highpass(float hz, float q) {
  const float w = 2 * (float)M_PI * hz / BEAT_SAMPLE_RATE, c = cosf(w);
  const float alpha = sinf(w) / (2 * q), a0 = 1 + alpha;
  b1 = -(1 + c) / a0;
  b0 = b2 = -b1 / 2;
  a1 = -2 * c / a0;
  a2 = (1 - alpha) / a0;
  z1 = z2 = 0;
}

inline float BeatDetector::Biquad::run(float x) {
  const float y = b0 * x + z1;
  z1 = b1 * x - a1 * y + z2;
  z2 = b2 * x - a2 * y;
  return y;
}

void BeatDetector::reset() {
  // Edges per band; the lower one is a single second-order filter, the upper one two.
  static const float LOW_HZ[BAND_COUNT]  = {35, 150, 400, 4000};
  static const float HIGH_HZ[BAND_COUNT] = {130, 400, 2500, 7000};
  for (int b = 0; b < BAND_COUNT; b++) {
    filters_[b][0].highpass(LOW_HZ[b], 0.707f);
    filters_[b][1].lowpass(HIGH_HZ[b], 0.541f);
    filters_[b][2].lowpass(HIGH_HZ[b], 1.307f);
    top_db_[b] = SILENCE_DB;
    for (float &e : energy_[b]) e = 0;
    for (float &d : recent_db_[b]) d = SILENCE_DB;
  }
  memset(tempo_history_, 0, sizeof(tempo_history_));
  memset(grid_history_, 0, sizeof(grid_history_));
  onset_top_ = 0;
  for (float &m : recent_mid_) m = 0;
  memset(places_, 0, sizeof(places_));
  memset(&out_, 0, sizeof(out_));
  forget_tempo();
}

void BeatDetector::forget_tempo() {
  hops_ = last_kick_ = 0;       // also empties the histories: only so many hops of them count
  period_ = next_beat_ = candidate_ = 0;
  candidate_count_ = weak_count_ = 0;
  tempo_hops_ = next_lag_ = 0;
  out_.locked = false;
  out_.bpm = out_.confidence = out_.phase = 0;
}

// --- Every hop -------------------------------------------------------------
void BeatDetector::measure_bands(const float *samples, float gain_db) {
  for (int b = 0; b < BAND_COUNT; b++) {
    float sum = 0;
    for (int i = 0; i < BEAT_HOP; i++) {
      const float y = filters_[b][2].run(filters_[b][1].run(filters_[b][0].run(samples[i])));
      sum += y * y;
    }
    // Averaged over three hops, otherwise the single waves of a 50 Hz bass show.
    energy_[b][2] = energy_[b][1];
    energy_[b][1] = energy_[b][0];
    energy_[b][0] = sum / BEAT_HOP;
    float db = to_db((energy_[b][0] + energy_[b][1] + energy_[b][2]) / 3) - gain_db;
    if (db < SILENCE_DB) db = SILENCE_DB;

    memmove(&recent_db_[b][1], &recent_db_[b][0], 4 * sizeof(float));
    recent_db_[b][0] = db;

    top_db_[b] -= 2.0f / BEAT_HOPS_PER_S;       // follows a quieter track at 2 dB/s
    if (top_db_[b] < db) top_db_[b] = db;

    out_.level_db[b] = db;
    const float rel = 1 + (db - top_db_[b]) / 24;   // 24 dB below the top = 0
    out_.level[b] = (rel < 0 || top_db_[b] < SILENCE_DB + 10) ? 0 : rel;
  }
}

// How much louder a band got within three hops. Weighted by the level: the kick is the
// loudest thing in the bass, a jump from very quiet to quiet is not one.
float BeatDetector::band_rise(int b) const {
  const float before = fmaxf(recent_db_[b][3], recent_db_[b][4]);
  const float rise = fminf(fmaxf(recent_db_[b][0] - before, 0), ONSET_MAX_DB);
  return rise * out_.level[b] * out_.level[b];
}

// For the grid: rise of the bass in amplitude, not in dB, so that the loudest wins.
float BeatDetector::bass_onset(float mid) {
  // The click comes a little before the bass has built up.
  const float click = fmaxf(fmaxf(mid, recent_mid_[0]), fmaxf(recent_mid_[1], recent_mid_[2]));
  recent_mid_[2] = recent_mid_[1];
  recent_mid_[1] = recent_mid_[0];
  recent_mid_[0] = mid;
  const float *db = recent_db_[BAND_LOW];
  const float rise = fmaxf(0, amplitude(db[0]) - amplitude(fmaxf(db[3], db[4])));
  return rise * (1 - CLICK_SHARE + CLICK_SHARE * fminf(1, click / CLICK_FULL));
}

void BeatDetector::detect_kick() {
  out_.kick = false;
  onset_top_ *= 1 - 0.25f / BEAT_HOPS_PER_S;     // forgets a loud passage in about 4 s
  const uint32_t gap = (uint32_t)(KICK_GAP_S * BEAT_HOPS_PER_S);
  // Once the grid is known, only an onset close to a beat is a kick. Otherwise the
  // notes of a rolling bass line count as well.
  const bool on_grid = !out_.locked || next_beat_ < KICK_WINDOW * period_ ||
                       next_beat_ > (1 - KICK_WINDOW) * period_;
  if (out_.onset > ONSET_MIN && out_.onset > KICK_RELATIVE * onset_top_ && on_grid &&
      hops_ - last_kick_ >= gap) {
    out_.kick = true;
    out_.kick_strength = out_.onset;
    last_kick_ = hops_;
  }
  if (out_.onset > onset_top_) onset_top_ = out_.onset;
}

const BeatOutput &BeatDetector::process(const float *samples, float gain_db) {
  measure_bands(samples, gain_db);
  const float mid = band_rise(BAND_MID);
  out_.onset = band_rise(BAND_LOW) + 0.5f * band_rise(BAND_LOWMID) + mid;
  tempo_history_[hops_ % BEAT_HISTORY] = out_.onset;
  const float bass = bass_onset(mid);
  grid_history_[hops_ % BEAT_HISTORY] = bass;
  if (period_ > 0) {
    const float at = (period_ - next_beat_ - ONSET_DELAY_HOPS) / period_;
    places_[(int)((at + 1) * PLACES + 0.5f) % PLACES] += bass;
  }
  hops_++;
  detect_kick();

  out_.beat = false;
  if (period_ > 0) {
    next_beat_ -= 1;
    if (next_beat_ <= 0) {
      out_.beat = out_.locked;
      next_beat_ += period_;
    }
  }
  // All at once would take 15 ms on the board, in which the other core waits with its picture.
  const int step = hops_ % TEMPO_EVERY;
  if (step == TEMPO_EVERY - TEMPO_SLICES && hops_ >= (uint32_t)TEMPO_MIN_HOPS) start_tempo();
  if (tempo_hops_ > 0) {
    correlate(step ? (LAGS - FIRST_LAG) / TEMPO_SLICES + 1 : LAGS);
    if (step == 0) {
      tempo_hops_ = 0;
      update_tempo();
      if (period_ > 0) update_grid();
    }
  }
  out_.bpm = out_.locked ? 60 * BEAT_HOPS_PER_S / period_ : 0;
  float phase = period_ > 0 ? 1 - next_beat_ / period_ : 0;
  out_.phase = phase < 0 ? 0 : phase >= 1 ? 0 : phase;
  return out_;
}

// --- Tempo and grid --------------------------------------------------------
// Bass onsets a number of hops before the newest one, between hops interpolated.
float BeatDetector::history_at(float hops_ago) const {
  const int i = (int)hops_ago;
  const float f = hops_ago - i;
  if (i < 0 || i + 1 >= BEAT_HISTORY || (uint32_t)i + 1 >= hops_) return 0;
  const uint32_t newest = hops_ - 1;
  return grid_history_[(newest - i) % BEAT_HISTORY] * (1 - f) +
         grid_history_[(newest - i - 1) % BEAT_HISTORY] * f;
}

// How well the music repeats after one, two, three and four beats of this length.
float BeatDetector::tempo_score(float period) const {
  static const float WEIGHT[4] = {0.3f, 0.25f, 0.2f, 0.25f};
  float score = 0;
  for (int k = 1; k <= 4; k++) {
    const int i = (int)(k * period);
    const float f = k * period - i;
    score += WEIGHT[k - 1] * (autocorr_[i] * (1 - f) + autocorr_[i + 1] * f);
  }
  return score;
}

// The onsets as they are now, for correlate().
void BeatDetector::start_tempo() {
  const int n = hops_ < BEAT_HISTORY ? (int)hops_ : BEAT_HISTORY;

  // In time order, without the mean and smoothed a little: kicks do not fall on
  // whole hops.
  float* const x = recent_onsets_;
  float mean = 0;
  for (int i = 0; i < n; i++) {
    x[i] = tempo_history_[(hops_ - n + i) % BEAT_HISTORY];
    mean += x[i];
  }
  mean /= n;
  float before = 0, power = 0;
  for (int i = 0; i < n; i++) {
    const float here = x[i] - mean;
    const float after = i + 1 < n ? x[i + 1] - mean : 0;
    x[i] = 0.25f * before + 0.5f * here + 0.25f * after;
    before = here;
    power += x[i] * x[i];
  }
  power_ = power / n;
  tempo_hops_ = n;
  next_lag_ = FIRST_LAG;
}

// How similar the onsets are to themselves a number of hops earlier, for the next lags.
void BeatDetector::correlate(int lags) {
  if (power_ <= 1e-3f) return;
  const float *const x = recent_onsets_;
  const int n = tempo_hops_;
  for (; lags > 0 && next_lag_ < LAGS; lags--, next_lag_++) {
    const int lag = next_lag_;
    float sum = 0;
    for (int i = lag; i < n; i++) sum += x[i] * x[i - lag];
    autocorr_[lag] = n > lag + 60 ? sum / (n - lag) / power_ : 0;
  }
}

void BeatDetector::update_tempo() {
  float best = 0, best_bpm = 0, current = 0;
  if (power_ > 1e-3f) {
    for (float bpm = BEAT_BPM_MIN; bpm <= BEAT_BPM_MAX; bpm += 0.25f) {
      const float score = tempo_score(60 * BEAT_HOPS_PER_S / bpm);
      if (score > best) { best = score; best_bpm = bpm; }
    }
    if (period_ > 0) current = tempo_score(period_);
  }
  const float period = best > 0 ? 60 * BEAT_HOPS_PER_S / best_bpm : 0;
  const bool  same = period_ > 0 && fabsf(period - period_) < 0.03f * period_;
  if (same) current = best;
  const float confidence = period_ > 0 ? current : best;
  out_.confidence = confidence > 1 ? 1 : confidence < 0 ? 0 : confidence;

  if (period_ > 0) {
    weak_count_ = current < KEEP_CONFIDENCE ? weak_count_ + 1 : 0;
    if (weak_count_ >= KEEP_WEAK_UPDATES) {
      out_.locked = false;
      period_ = 0;
      candidate_count_ = 0;
      return;
    }
  }
  if (best < LOCK_CONFIDENCE) {
    candidate_count_ = 0;
    return;
  }
  if (same) {
    period_ += 0.3f * (period - period_);
    candidate_count_ = 0;
    return;
  }
  if (period_ > 0 && best < CHANGE_ADVANTAGE * current) {
    candidate_count_ = 0;
    return;
  }
  // A new tempo has to show up several times in a row.
  if (candidate_ > 0 && fabsf(period - candidate_) < 0.03f * candidate_) candidate_count_++;
  else candidate_count_ = 1;
  candidate_ = period;
  if (candidate_count_ >= (period_ > 0 ? CHANGE_UPDATES : 3)) {
    period_ = period;
    candidate_count_ = 0;
    weak_count_ = 0;
    out_.locked = true;
    start_grid();
  }
}

// How strong the bass onsets of the last beats are if one of them was this long ago.
float BeatDetector::grid_score(float ago) const {
  ago -= period_ * floorf(ago / period_);
  float sum = 0, weight = 1;
  for (int k = 0; k < 8; k++) {
    sum += weight * history_at(ago + k * period_);
    weight *= 0.9f;
  }
  return sum;
}

// Bass onsets around this place in the beat.
float BeatDetector::place_score(int place) const {
  return places_[place] + 0.5f * (places_[(place + 1) % PLACES] +
                                  places_[(place + PLACES - 1) % PLACES]);
}

// The tempo is new: put the grid where the bass was strongest in the last seconds.
void BeatDetector::start_grid() {
  float best = -1, best_ago = 0;
  for (float ago = 0; ago < period_; ago += 0.5f) {
    const float score = grid_score(ago);
    if (score > best) { best = score; best_ago = ago; }
  }
  next_beat_ = period_ - best_ago - ONSET_DELAY_HOPS;
  if (next_beat_ <= 0) next_beat_ += period_;

  memset(places_, 0, sizeof(places_));
  const int known = hops_ < BEAT_HISTORY ? (int)hops_ : BEAT_HISTORY;
  for (int ago = 0; ago < known - 1; ago++) {
    float at = (best_ago - ago) / period_;
    at -= floorf(at);
    places_[(int)(at * PLACES + 0.5f) % PLACES] += history_at(ago);
  }
}

void BeatDetector::update_grid() {
  // Off-beat bass and hi-hats are often as strong as the kick, and in a break they are
  // alone. So the place of the beat is decided over a long time, not by the last bars.
  int best = 0;
  for (int i = 0; i < PLACES; i++) {
    places_[i] *= 1 - TEMPO_EVERY / BEAT_HOPS_PER_S / PLACE_MEMORY_S;
    if (place_score(i) > place_score(best)) best = i;
  }
  const float here = fmaxf(place_score(0), fmaxf(place_score(1), place_score(PLACES - 1)));
  if (best > 1 && best < PLACES - 1 && place_score(best) > MOVE_ADVANTAGE * here) {
    float moved[PLACES];
    for (int i = 0; i < PLACES; i++) moved[i] = places_[(i + best) % PLACES];
    memcpy(places_, moved, sizeof(places_));
    next_beat_ += period_ * best / PLACES;
    if (next_beat_ > period_) next_beat_ -= period_;
  }

  // Follow the music closely: small corrections towards the onsets next to the grid.
  if (out_.confidence < KEEP_CONFIDENCE) return;    // pause: let the grid run on
  const float middle = period_ - next_beat_ - ONSET_DELAY_HOPS;
  float score = 0, error = 0;
  for (float d = -0.1f * period_; d <= 0.1f * period_; d += 0.5f) {
    const float s = grid_score(middle + d);
    if (s > score) { score = s; error = -d; }
  }
  next_beat_ += 0.3f * error;
  // Pulled past the beat: it is due now. Skipping it would shift every count of beats.
  if (next_beat_ <= 0) next_beat_ = 0.01f;
}
