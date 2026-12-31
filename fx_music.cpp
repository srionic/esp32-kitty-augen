#include "fx_music.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "line_canvas.h"
#include "music.h"

static const uint16_t kWhite  = LINE_RGB(255, 255, 255);
static const uint16_t kGreen  = LINE_RGB(60, 220, 120);
static const uint16_t kOrange = LINE_RGB(250, 160, 40);
static const uint16_t kBlue   = LINE_RGB(90, 170, 250);
static const uint16_t kDrop   = LINE_RGB(250, 90, 60);
static const uint16_t kRed    = LINE_RGB(255, 60, 50);
static constexpr uint16_t gray(int v) { return LINE_RGB(v, v, v); }

static const int kMid      = PANEL_WIDTH / 2;
static const int kDotSpace = 70;  // the two dots left and right of the middle
static const int kBarW = 56, kBarH = 72, kBarStep = 68, kBarY = 280;
static const int kDropBeats = 20;  // a kick that was gone for fewer is just back

static const char* const kBand[BAND_COUNT]   = {"BASS", "LOW", "MID", "HIGH"};
static const uint16_t kBandColor[BAND_COUNT] = {LINE_RGB(230, 60, 70), LINE_RGB(240, 150, 40),
                                                LINE_RGB(90, 200, 90), LINE_RGB(80, 150, 250)};

// The current frame. The lines only read it.
static struct {
  const char* error;
  char        count[8], top[16], tempo[16], level[24];
  uint16_t    count_color, ring_color, top_color;
  int         reached;      // dots of the ring
  int         depth;        // pixels of the bar under NO KICK, -1 = no bar
  int         beat_r, kick_r;
  int         bar[BAND_COUNT];
  bool        clip;
} s_f;

// The place of the 32 dots, the 1 at the top.
static int16_t s_ring[32][2];

// Jumps to full size on the event and shrinks. Small on purpose: nothing here may flash
// the whole display to the beat (photosensitive epilepsy, see README.md).
static int dot_radius(uint32_t age_ms) { return age_ms < 250 ? 30 - (int)age_ms * 22 / 250 : 8; }

void fx_music_begin(void) {
  static uint32_t beats, kicks, beat_ms, kick_ms;
  static bool     ready = false;
  if (!ready) {
    ready = true;
    for (int i = 0; i < 32; i++) {
      const float a = (i / 32.0f - 0.25f) * 6.2831853f;
      s_ring[i][0] = (int16_t)(kMid + lroundf(222 * cosf(a)));
      s_ring[i][1] = (int16_t)(kMid + lroundf(222 * sinf(a)));
    }
  }
  static MusicState m;
  music_get(&m);
  const uint32_t ms = millis();
  s_f.error = m.error;
  if (m.beats != beats) { beats = m.beats; beat_ms = ms; }
  if (m.kicks != kicks) { kicks = m.kicks; kick_ms = ms; }
  s_f.beat_r = dot_radius(ms - beat_ms);
  s_f.kick_r = dot_radius(ms - kick_ms);

  const SongOutput& song = m.song;
  if (song.count) snprintf(s_f.count, sizeof(s_f.count), "%d", song.count);
  else strcpy(s_f.count, "--");
  s_f.reached     = song.count;
  s_f.count_color = song.count_known ? kWhite : gray(110);
  s_f.ring_color  = song.count_known ? kGreen : gray(130);

  const uint32_t back = ms - m.back_ms;
  s_f.depth  = -1;
  s_f.top[0] = 0;
  if (song.gone) {
    snprintf(s_f.top, sizeof(s_f.top), "NO KICK %d", song.gone_beats);
    s_f.top_color = kBlue;
    s_f.depth     = (int)(160 * song.depth);
  } else if (m.back_ms && m.back_after >= kDropBeats && back < 4000) {
    strcpy(s_f.top, "DROP");
    s_f.top_color = kDrop;
  } else if (m.back_ms && back < 1000) {
    strcpy(s_f.top, "KICK");
    s_f.top_color = kOrange;
  }

  if (m.beat.locked) snprintf(s_f.tempo, sizeof(s_f.tempo), "%.1f BPM", m.beat.bpm);
  else strcpy(s_f.tempo, song.silent ? "NO MUSIC" : "LISTENING");
  snprintf(s_f.level, sizeof(s_f.level), "%.0f/%.0f dB +%.0f", m.level_db[0], m.level_db[1], m.gain);
  for (int b = 0; b < BAND_COUNT; b++) {
    s_f.bar[b] = (int)(constrain(m.beat.level[b], 0.0f, 1.0f) * (kBarH - 2));
  }
  s_f.clip = m.clip_ms && ms - m.clip_ms < 1500;
}

void fx_music_render(bool column, int index, uint16_t* out) {
  LineCanvas c = {column, index, out};
  c.clear();
  if (s_f.error) {
    c.text(kMid, 190, 4, kRed, "NO MICROPHONE");
    c.text(kMid, 250, 2, kWhite, s_f.error);
    return;
  }
  for (int i = 0; i < 32; i++) {
    c.disk(s_ring[i][0], s_ring[i][1], i % 4 ? 3 : 6, i < s_f.reached ? s_f.ring_color : gray(50));
  }
  c.text(kMid, 38, s_f.depth < 0 ? 4 : 3, s_f.top_color, s_f.top);
  if (s_f.depth >= 0) {
    c.rect(kMid - 80, 70, 160, 6, gray(50));
    c.rect(kMid - 80, 70, s_f.depth, 6, kBlue);
  }
  c.disk(kMid - kDotSpace, 115, s_f.beat_r, kGreen);
  c.disk(kMid + kDotSpace, 115, s_f.kick_r, kOrange);
  c.text(kMid - kDotSpace - 60, 108, 2, gray(140), "BEAT");
  c.text(kMid + kDotSpace + 60, 108, 2, gray(140), "KICK");
  c.text(kMid, 164, 10, s_f.count_color, s_f.count);
  c.text(kMid, 246, 3, gray(190), s_f.tempo);
  for (int b = 0; b < BAND_COUNT; b++) {
    const int x = kMid + (2 * b - BAND_COUNT + 1) * kBarStep / 2 - kBarW / 2;
    c.rect(x, kBarY, kBarW, kBarH, gray(60));
    c.rect(x + 1, kBarY + 1, kBarW - 2, kBarH - 2, 0);
    c.rect(x + 1, kBarY + kBarH - 1 - s_f.bar[b], kBarW - 2, s_f.bar[b], kBandColor[b]);
    c.text(x + kBarW / 2, kBarY + kBarH + 6, 2, gray(140), kBand[b]);
  }
  if (s_f.clip) c.text(kMid, 388, 3, kRed, "TOO LOUD");
  else c.text(kMid, 392, 2, gray(150), s_f.level);
}
