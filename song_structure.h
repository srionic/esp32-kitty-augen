// song_structure.h -- is the kick there, for how long not, and a beat counter from 1 to 32.
//
// Sits on top of BeatDetector and hears only the past, like the eyes will. Plain C++
// without Arduino, so that mic_test.py can measure it against labelled tracks.
//
//   gone    the kick is missing. Fill, pause or break? At that moment nobody can know, so there
//           is only this one message, and `depth` grows with the time. Not when the music is
//           off or was only turned down.
//   back    the kick is back; after a long gap that is the drop
//   count   place in the phrase of 32 beats (8 bars) that nearly all techno is built from.
//           1 is where kicks, basses and hi-hats come and go. Learned from those changes,
//           so it takes until the second or third of them; `count_known` tells.

#pragma once

#include "beat_detector.h"

struct SongOutput {
  bool  beat;           // a new beat: count has changed
  int   count;          // 1..32, 0 = no music yet
  bool  count_known;    // false: runs, but nothing has confirmed where the 1 is
  bool  gone_start;     // in this hop: the kick is missing
  bool  gone;           // it is still missing
  bool  back;           // in this hop: the kick is back, a drop if it was gone for long
  int   gone_beats;     // for how long so far; with `back` for how long altogether
  float depth;          // the same as 0..1, for the designs: 1 from 8 bars on
  bool  silent;         // the music is off
  bool  stopped;        // in this hop: it has been off for 8 beats, everything starts over
  float kick_level;     // 0..about 1: the last kick compared with the usual one
};

struct SongTuning {
  float kick_gone      = 0.68f;  // of the usual kick: weaker is no kick
  float kick_back      = 0.72f;
  float as_always      = 0.85f;  // of the same beat one or two bars ago: nothing has gone
  float shape_share    = 0.3f;   // how much the shape of the hit counts against its strength
  float gone_after     = 3;      // beats without a kick
  float back_confirm   = 2;      // kicks before it counts as back, off the 8-beat grid
  float back_strong    = 0.9f;   // of the usual kick: such a one needs no second
  float full_depth     = 32;     // beats
  float volume_step    = 2;      // dB that the bands fall when the volume is turned down,
  float volume_spread  = 3;      // how much they may differ in that,
  float volume_shape   = 0.85f;  // and how much the bass still has to look like the usual kick
  float volume_noise   = -101;   // dB: highs below this are noise and do not count for it
  float silent_below   = 30;     // dB below the usual loudness
  float hint_after     = 20;     // beats; the end of so long a gap is a hint for the 1
  float back_weight    = 40;     // how strong a hint, in dB of level change
  float place_memory   = 256;    // beats
  float band_max       = 12;     // dB of change that count per band
  float change_min     = 6;      // dB, summed over the bands; less is no hint
  float change_max     = 24;
  float move_score     = 15;     // hints another place needs before the 1 may move there
  float move_ratio     = 1.4f;   // and that many times those of the present 1
  float move_ratio_known = 1.05f;    // the same once the 1 has been known,
  float move_after_known = 4;        // and for so many beats in a row
  float known_score    = 20;
  float known_ratio    = 1.4f;   // best place against the best other one
};

class SongStructure {
public:
  SongTuning tuning;
  SongStructure() { reset(); }
  void reset();

  /** Call after every BeatDetector::process() with its result. On `stopped` call
   *  BeatDetector::forget_tempo(), otherwise the count starts again in the silence. */
  const SongOutput &process(const BeatOutput &in);

private:
  static const int HOPS  = 128;       // ring buffer: 1.45 beats at the slowest tempo
  static const int SHAPE = 16;        // parts of a beat
  static const int KICKS = 16;        // so many make the usual kick
  static const int BEATS = 32;        // the same per beat
  void follow(const BeatOutput &in);
  void judge_beat();
  void learn_kick(const float *shape, float kick);
  bool turned_down();
  float volume_fall(int earlier) const;
  void judge_change();
  void hint(long beat, float weight);
  void place_grid();

  float    low_[5];                   // bass amplitude, newest first
  float    rise_[HOPS];
  float    power_[HOPS][BAND_COUNT];
  uint32_t hops_;
  float    period_;                   // hops per beat, 0 = no music yet
  float    clock_;                    // 0..1 within the beat
  int      other_tempo_, other_place_;    // beats in a row on which the detector disagreed
  bool     judged_;                   // the last beat has been looked at
  long     beat_;                     // number of the beat, -1 = none yet
  float    db_[BEATS][BAND_COUNT];
  float    kicks_[KICKS];             // strength of the last kicks
  int      kick_count_;
  float    usual_;                    // their median
  float    likeness_;                 // of the last beat with the usual shape, whatever its strength
  float    shape_[SHAPE];             // usual course of the bass over one beat, without its mean
  int      gone_, back_, played_;     // beats in a row without / with kick, kicks so far
  long     gone_since_;
  float    places_[32];               // hints for the 1 by beat number modulo 32
  int      one_;                      // place of the 1
  int      move_wait_;                // beats for which another place has been better
  float    levels_[8];                // kick levels of the last two bars
  float    loud_db_;                  // usual loudness
  int      silent_;                   // beats in a row without music
  bool     was_known_;                // the count has been known with this 1
  SongOutput out_;
};
