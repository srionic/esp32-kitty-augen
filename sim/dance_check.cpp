// Run with make -C sim check-dance SAN=1. Plays the made up music of music.cpp and checks what the
// eyes do: the choreography itself (dance.cpp), and the light of the finished pictures of every
// eye, because nothing may flash more than three times per second (photosensitive epilepsy).
//   dance_check DIR [NAME]    also writes pictures: DIR/<name>_<moment>.raw, see eye_shots.cpp;
//                             NAME: only this eye
#include <algorithm>
#include <functional>
#include <vector>

#define main pixel_hash_main
#include "pixel_hash.cpp"
#undef main

static int s_failed = 0;
static void check(bool ok, const char* what, float value) {
  if (ok) return;
  s_failed++;
  printf("FAILED: %s (%.3f)\n", what, value);
}

#ifndef SIM_BPM
#define SIM_BPM 126
#endif
static const float kBeat = 60000.0f / SIM_BPM;

// --- The choreography ----------------------------------------------------------
// 16 bars with a gap of so many beats after beat 32, at 40 pictures per second.
struct Seen {
  float lids_low = 1, lids_after = 0, flash = 0, force = 0, zoom = 1, zoom_before = 1, jump = 0;
  int   flashes = 0;
};
static Seen play(int gap, bool touched) {
  Dance dance;
  Seen  seen;
  bool  lit = false;
  float x = 0;
  for (uint32_t t = 0; t < 96 * kBeat; t += 25) {
    const int beat = (int)(t / kBeat);
    DanceCue  cue  = {};
    cue.playing    = true;
    cue.known      = true;
    cue.count      = beat % 32 + 1;
    cue.phrase     = beat / 32;
    cue.period_ms  = kBeat;
    cue.beat_ms    = (uint32_t)(beat * kBeat);
    const int missing = beat - 32 + 1;
    cue.gone = missing > 3 && missing <= gap;
    if (cue.gone) cue.gone_beats = missing;
    const uint32_t back = (uint32_t)((32 + gap + 0.35f) * kBeat);
    if (gap > 3 && t >= back && t < back + 10000) {
      cue.drop    = gap;
      cue.drop_ms = back;
    }
    const DancePose& p = dance.update(t, cue, touched);
    if (missing > 0 && missing <= gap) seen.lids_low = min(seen.lids_low, p.lids);
    if (t > back + 700 && !seen.lids_after) seen.lids_after = p.lids;
    if (beat < 32) seen.zoom_before = max(seen.zoom_before, p.zoom);
    seen.zoom  = max(seen.zoom, p.zoom);
    seen.flash = max(seen.flash, p.flash);
    if (p.drop_s < 100) seen.force = max(seen.force, p.force);
    if (p.flash > 0.1f && !lit) seen.flashes++;
    lit = p.flash > 0.1f;
    if (t) seen.jump = max(seen.jump, fabsf(p.x - x));
    x = p.x;
    check(p.zoom >= 1 && p.zoom < 1.5f && p.speed(0.1f, 9) > 0 && p.speed(0.1f, 9) < 3.6f && p.calm <= 1 && p.lids > 0, "pose in range", p.zoom);
  }
  return seen;
}

static void check_choreography() {
  const Seen none = play(0, false), fill = play(4, false), eight = play(8, false), sixteen = play(16, false),
             long_ = play(32, false), touched = play(32, true);
  check(none.lids_low == 1 && none.flash == 0, "without a gap awake and no flash", none.flash);
  check(none.zoom_before < 1.05f, "the pulse is small", none.zoom_before);
  check(none.jump < 0.5f, "the gaze glides", none.jump);
  check(fill.lids_low > 0.85f, "a fill does not make sleepy", fill.lids_low);
  check(eight.lids_low > 0.8f && eight.lids_low < 0.97f, "8 beats: a little calm", eight.lids_low);
  // Nothing after a fill, from 7 beats on the longer the gap, the stronger. From 14 beats on it is the whole drop.
  Seen before = none;
  for (int gap = 4; gap <= 32; gap++) {
    const Seen now = play(gap, false);
    // The pulse of the bar adds to the zoom, so that one is not exact.
    check(gap < 7 ? now.force == 0 : gap <= 14 ? now.force > before.force : now.force == 1, "force grows with the gap", gap);
    check(now.flash >= before.flash && now.zoom >= before.zoom - 0.02f, "light and zoom grow with the gap", gap);
    check(now.flashes <= 1 && (gap < 14 || now.flashes == 1), "lights up once", gap);
    before = now;
  }
  check(fill.flash == 0 && fill.zoom < 1.05f, "4 beats: no light, only the pulse", fill.zoom);
  check(eight.flash > 0.2f && eight.flash < 0.5f && fabsf(eight.force - 0.5f) < 0.01f, "8 beats: a small drop", eight.flash);
  check(sixteen.flashes == 1 && sixteen.zoom > 1.12f, "16 beats: a drop", sixteen.zoom);
  check(long_.lids_low > 0.55f && long_.lids_low < 0.75f, "32 beats: sleepy, but open", long_.lids_low);
  check(long_.flashes == 1 && long_.flash > 0.6f && long_.zoom > 1.2f, "32 beats: a strong drop", long_.flash);
  check(long_.lids_after > 0.95f, "awake right after the drop", long_.lids_after);
  check(touched.lids_low > 0.95f, "a touched eye stays awake", touched.lids_low);

  // Two drops close together light up only once.
  Dance dance;
  int   flashes = 0;
  bool  lit = false;
  for (uint32_t t = 0; t < 12000; t += 25) {
    DanceCue cue = {true, true, false, 1, 0, 0, kBeat, t, 0, 0};
    if (t >= 2000) { cue.drop = 32; cue.drop_ms = t < 5000 ? 2000 : 5000; }
    const float flash = dance.update(t, cue, false).flash;
    if (flash > 0.1f && !lit) flashes++;
    lit = flash > 0.1f;
  }
  check(flashes == 1, "one flash within the pause", flashes);

  // A small drop soon after a real one does not cut it off; a real one cuts in after a small one.
  for (const bool drop_first : {true, false}) {
    Dance     both;
    DancePose at;
    for (uint32_t t = 0; t < 6000; t += 25) {
      DanceCue cue = {true, true, false, 1, 0, 0, kBeat, t, 0, 0};
      if (t >= 1000) { cue.drop_ms = t < 4000 ? 1000 : 4000; cue.drop = (t < 4000) == drop_first ? 32 : 8; }
      at = both.update(t, cue, false);
    }
    check(at.force == 1 && fabsf(at.drop_s - (drop_first ? 5 : 2)) < 0.1f, "the drop goes before the small one", at.drop_s);
  }

  // Music off: back to the plain eye.
  DancePose p;
  for (uint32_t t = 12000; t < 60000; t += 25) p = dance.update(t, DanceCue(), false);
  check(p.follow == 0 && p.zoom == 1 && p.speed(0, 9) == 1 && p.lids == 1 && p.calm == 0, "neutral without music", p.follow);
}

// The musical time: on the beat, never backwards, in step again soon after a break and after the 1
// has turned out to be somewhere else, and the same on a board that only gets the cues.
static int apart(uint32_t a, uint32_t b, uint32_t span = SONG_PHRASE_MS) {
  const int d = (int)((a % span + span - b % span) % span);
  return min(d, (int)span - d);
}
static void check_song() {
  for (float bpm : {92.0f, 126.0f, 152.0f}) {
    const float period = 60000 / bpm;
    Dance    left, right;
    uint32_t song = 0, before = 0, other = 0;
    int      worst = 0, eyes = 0, hurry = 0;
    for (uint32_t t = 0; t < 512 * period; t += 25) {
      const int beat = (int)(t / period);
      // Silence, music, from beat 100 on another 1, a break from 200 to 232, silence from 400 on.
      const int count = (beat < 100 ? beat : beat + 11) % 32;
      DanceCue  cue   = {};
      cue.playing     = beat >= 16 && beat < 400;
      cue.count       = count + 1;
      cue.period_ms   = period;
      cue.beat_ms     = (uint32_t)ceilf(beat * period);
      cue.gone        = beat >= 203 && beat < 232;
      cue.gone_beats  = cue.gone ? beat - 199 : 0;
      if (beat >= 232 && beat < 250) { cue.drop = 32; cue.drop_ms = (uint32_t)(232 * period); }
      if (!cue.playing) {
        cue.period_ms = SONG_BEAT_MS;
        cue.count     = song % SONG_PHRASE_MS / SONG_BEAT_MS + 1;
        cue.phrase    = song / SONG_PHRASE_MS;
        cue.beat_ms   = t - 25 - song % SONG_BEAT_MS;
      } else {
        cue.phrase = dance_phrase(cue, t - 25, song);
      }
      before = song;
      song   = left.update(t, cue, false).song;
      if (t > 8000) other = right.update(t, cue, false).song;  // was switched on later
      if (t) hurry = max(hurry, (int)(song - before));
      const bool settled = (beat > 45 && beat < 100) || (beat > 145 && beat < 200) || (beat > 262 && beat < 400);
      if (settled) worst = max(worst, apart(song, (uint32_t)((count + t / period - beat) * SONG_BEAT_MS)));
      if (settled) eyes = max(eyes, abs((int)(song % SONG_WRAP_MS - other % SONG_WRAP_MS)));
    }
    check(worst < 40, "the musical time is on the beat, ms off", worst);
    check(eyes < 10, "both eyes have the same musical time, ms apart", eyes);
    check(hurry >= 0 && hurry < 100, "the musical time never jumps", hurry);
  }
}

// --- Light of the pictures -------------------------------------------------------
// A flash is a pair of opposite changes of at least 10 % of full light, where the darker side is
// below 80 %, over at least a quarter of the picture (WCAG 2.3.1). Measured on 8 x 8 fields: how
// often does the light change within one second in a quarter of them? They need not do it at the
// same moment, so this is stricter; but a field that gets brighter while its neighbor gets darker,
// because something moves, does not count twice.
static const int kFields = 8, kFps = 40;
struct Flicker {
  float  low[kFields * kFields], high[kFields * kFields];
  int8_t dir[kFields * kFields];
  std::vector<uint32_t> changes[kFields * kFields];
  bool     started = false;
  int      worst = 0;
  uint32_t worst_ms = 0;
};

static float light_of(uint16_t p) {
  static float linear[256];
  if (!linear[255]) for (int i = 0; i < 256; i++) linear[i] = powf(i / 255.0f, 2.2f);
  return 0.2126f * linear[(p >> 11) * 255 / 31] + 0.7152f * linear[((p >> 5) & 63) * 255 / 63] +
         0.0722f * linear[(p & 31) * 255 / 31];
}

// Returns how often it changed within the last second.
static int measure(Flicker& f, uint32_t ms) {
  float field[kFields * kFields] = {};
  int   count[kFields * kFields] = {};
  for (int y = 1; y < PANEL_HEIGHT; y += 4) {
    for (int x = 1; x < PANEL_WIDTH; x += 4) {
      const int i = y * kFields / PANEL_HEIGHT * kFields + x * kFields / PANEL_WIDTH;
      field[i] += light_of(s_picture[y * PANEL_WIDTH + x]);
      count[i]++;
    }
  }
  int within[kFields * kFields];
  for (int i = 0; i < kFields * kFields; i++) {
    const float v = field[i] / count[i];
    if (!f.started) { f.low[i] = f.high[i] = v; f.dir[i] = 0; }
    f.low[i]  = min(f.low[i], v);
    f.high[i] = max(f.high[i], v);
    const bool up = v - f.low[i] > 0.1f && f.low[i] < 0.8f, down = f.high[i] - v > 0.1f && v < 0.8f;
    if (f.dir[i] <= 0 && up) { f.dir[i] = 1; f.high[i] = v; f.changes[i].push_back(ms); }
    else if (f.dir[i] >= 0 && down) { f.dir[i] = -1; f.low[i] = v; f.changes[i].push_back(ms); }
    within[i] = 0;
    for (uint32_t c : f.changes[i]) within[i] += ms - c < 1000;
  }
  f.started = true;
  std::sort(within, within + kFields * kFields, std::greater<int>());
  const int quarter = within[kFields * kFields / 4 - 1];
  if (quarter > f.worst) { f.worst = quarter; f.worst_ms = ms; }
  return quarter;
}

int main(int argc, char** argv) {
  check_choreography();
  check_song();
  printf("choreography %s\n", s_failed ? "FAILED" : "OK");
  static const struct { float beat; const char* name; } k_moments[] = {
      {68.1f, "beat1"}, {70.5f, "beat3"}, {106, "calm10"}, {122, "sleepy"},
      {128.45f, "drop0"}, {128.7f, "drop1"}, {129.2f, "drop2"}, {130.2f, "drop4"}};
  for (unsigned e = 0; e < EYE_GALLERY_NUM; e++) {
    eye_renderer_set_active(&eye_gallery[e]);
    if (g_eye->fx == FX_MUSIC || (argc > 2 && strcmp(argv[2], g_eye->name))) continue;
    g_eye_side = EYE_SIDE_LEFT;
    s_rand     = 1;
    eye_anim_init();
    eye_anim_reset_epoch(1234);
    eye.blink.state = NOBLINK;
    // From the middle of the third phrase over the long gap to 14 beats after the drop. Then seven
    // more rounds, because the designs are somewhere else in their movement each time: with the
    // fill of 4 beats and the small drop after 8 beats, too.
    // The first second does not count: there the clock was set back.
    uint32_t round = 8;  // not from 0: the clock of the designs falls behind and must not get below 0
    Flicker  f;
    uint32_t step = 0;
    size_t   shot = 0;
    int      off = 0, off_song = 0;  // of the two clocks, ms
    int      small = 0;  // the most around the small drops
    for (int pass = 0; pass < 8; pass++, round++) {
      static const struct { int from, to; } k_parts[] = {{26, 44}, {54, 78}, {118, 146}};
      for (int part = pass ? 0 : 2; part < 3; part++) {
        const uint32_t from = (uint32_t)((round * 128 + (pass ? k_parts[part].from : 64)) * kBeat);
        const uint32_t to   = (uint32_t)((round * 128 + k_parts[part].to) * kBeat);
        for (uint32_t ms = from; ms < to; ms += 1000 / kFps) {
          s_now_us = ms * 1000;
          if (ms / 100 != (ms - 1000 / kFps) / 100) eye_anim_on_pulse(++step);
          frame((g_eye->iris_min + g_eye->iris_max) / 2);
          const int changes = ms - from > 1000 ? measure(f, ms) : 0;
          if (part < 2) small = max(small, changes);
          const float beat = ms / kBeat - round * 128;
          if (beat > 142 || (beat > 82 && beat < 92)) {  // some time after a gap
            const float song = ms / kBeat * SONG_BEAT_MS;
            off      = max(off, apart(stage_clock_ms(), (uint32_t)song, SONG_BAR_MS));
            off_song = max(off_song, apart(stage_song_ms(), (uint32_t)song));
          }
          if (argc > 1 && shot < sizeof(k_moments) / sizeof(k_moments[0]) && beat >= k_moments[shot].beat) {
            char path[512];
            snprintf(path, sizeof path, "%s/%s_%s.raw", argv[1], g_eye->name, k_moments[shot++].name);
            if (FILE* file = fopen(path, "wb")) {
              fwrite(s_picture, sizeof s_picture, 1, file);
              fclose(file);
            }
          }
        }
      }
    }
    // Three flashes are six changes. The strobe of the sticker at a real drop is an exception, see
    // has_strobe() in stage.cpp.
    const bool strobe = g_eye->fx == FX_STICKER, many = f.worst > (strobe ? 22 : 6) || small > 6;
    if (g_eye->fx) check(off < 100, "the clock of the design is in step with the bars, ms off", off);
    check(off_song < 60, "the musical time in the pictures, ms off", off_song);
    printf("%-18s at most %d changes of light per second, at beat %.1f; small drops %d; clocks %d and %d ms off%s%s\n", g_eye->name, f.worst,
           fmodf(f.worst_ms / kBeat, 128), small, off, off_song, strobe ? "  (strobe)" : "", many ? "  TOO MANY" : "");
    if (many) s_failed++;
  }
  printf("%s\n", s_failed ? "FAILED" : "all OK");
  return s_failed != 0;
}
